/******************************************************************************
* Copyright (C) 2010 - 2022 Xilinx, Inc.  All rights reserved.
* Copyright (C) 2023 - 2025 Advanced Micro Devices, Inc. All Rights Reserved.
* SPDX-License-Identifier: MIT
******************************************************************************/

/*****************************************************************************/
/**
 * @file xusbps_ch9.c
 *
 * This file contains the implementation of the chapter 9 code for the example.
 *
 *<pre>
 * MODIFICATION HISTORY:
 *
 * Ver   Who  Date     Changes
 * ----- ---- -------- ---------------------------------------------------------
 * 1.00a jz  10/10/10 First release
 * 1.04a nm  02/05/13 Fixed CR# 696550.
 *		      Added template code for Vendor request.
 * 1.04a nm  03/04/13 Fixed CR# 704022. Implemented TEST_MODE Feature.
 * 1.06a kpc 11/11/13 Always use global memory for dma operations
 * 2.1   kpc 4/29/14  Align dma buffers to cache line boundary
 * 2.4	 vak 4/01/19  Fixed IAR data_alignment warnings
 * 2.9   nd  3/18/24  Fixed failures reported by CV test suite.
 * 2.10  ka  21/08/25 Fixed GCC warnings
 *</pre>
 ******************************************************************************/

/***************************** Include Files *********************************/


#include "xparameters.h"	/* XPAR parameters */
#include "xusbps.h"		/* USB controller driver */
#include "xusbps_hw.h"		/* USB controller driver */

#include "xusbps_ch9.h"
#include "usb0_personality.h"
#include "usb_storage_service.h"
#include "usb_sdd_service.h"
#include "usb_sdd_vendor.h"
#include "xil_printf.h"
#include "xil_cache.h"
#include "xil_exception.h"
#include "xpseudo_asm.h"

#include "sleep.h"

/* #define CH9_DEBUG */

#ifdef CH9_DEBUG
#include <stdio.h>
#define printf xil_printf
#endif

/************************** Constant Definitions *****************************/
/**************************** Type Definitions *******************************/

/***************** Macros (Inline Functions) Definitions *********************/

/************************** Function Prototypes ******************************/

static void XUsbPs_StdDevReq(XUsbPs *InstancePtr,
			     XUsbPs_SetupData *SetupData);

static int XUsbPs_HandleVendorReq(XUsbPs *InstancePtr,
				  XUsbPs_SetupData *SetupData);
extern void XUsbPs_ClassReq(XUsbPs *InstancePtr,
			    XUsbPs_SetupData *SetupData);
extern u32 XUsbPs_Ch9SetupDevDescReply(u8 *BufPtr, u32 BufLen);
extern u32 XUsbPs_Ch9SetupCfgDescReply(u8 *BufPtr, u32 BufLen);
extern u32 XUsbPs_Ch9SetupStrDescReply(u8 *BufPtr, u32 BufLen, u8 Index);
extern void XUsbPs_SetConfiguration(XUsbPs *InstancePtr, int ConfigIdx);
extern void XUsbPs_SetConfigurationApp(XUsbPs *InstancePtr,
				       XUsbPs_SetupData *SetupData);
extern void XUsbPs_SetInterfaceHandler(XUsbPs *InstancePtr,
				       XUsbPs_SetupData *SetupData);

/*****************************************************************************/
/**
* IRQ-guarded EP0 (control) send.
*
* XUsbPs_EpBufferSend (XUsbPs_EpQueueRequest) primes the endpoint via a
* non-atomic dQH-overlay / ATDTW (USBCMD) / ENDPTPRIME read-modify-write
* sequence with no internal locking. These EP0 replies run from the USB ISR,
* but the controller's poll-context EP0 re-prime path touches the same
* ENDPTPRIME register, so a preempting USB interrupt can corrupt an in-flight
* prime and leave the dTD active-but-never-serviced. Mask IRQ around every EP0
* send to keep priming atomic. The restore only re-enables IRQ when it was
* enabled on entry, so this is safe from ISR context (IRQ already masked).
******************************************************************************/
int XUsbPs_Ep0GuardedSend(XUsbPs *InstancePtr, const u8 *BufferPtr,
				 u32 BufferLen)
{
	u32 Cpsr = mfcpsr();
	int Status;

	Xil_ExceptionDisableMask(XIL_EXCEPTION_IRQ);
	Status = XUsbPs_EpBufferSend(InstancePtr, 0U, (u8 *)BufferPtr, BufferLen);
	if (Status != XST_SUCCESS) {
		/* Reclaim the two IN descriptors only after DMA stops. A new
		 * SETUP clears the control stall and starts a fresh transfer. */
		u32 base = InstancePtr->Config.BaseAddress;
		u32 in = 1U << 16;
		XUsbPs_WriteReg(base, XUSBPS_EPFLUSH_OFFSET, in);
		for (unsigned i = 0; i < 10000U; ++i) {
			if (!(XUsbPs_ReadReg(base, XUSBPS_EPFLUSH_OFFSET) & in)) {
				XUsbPs_WriteReg(base, XUSBPS_EPCOMPL_OFFSET, in);
				(void)XUsbPs_ReconfigureEp(InstancePtr, &InstancePtr->DeviceConfig,
							    0, XUSBPS_EP_DIRECTION_IN, 0);
				break;
			}
		}
		XUsbPs_EpStall(InstancePtr, 0, XUSBPS_EP_DIRECTION_IN | XUSBPS_EP_DIRECTION_OUT);
	}
	if ((Cpsr & XIL_EXCEPTION_IRQ) == 0U) {
		Xil_ExceptionEnableMask(XIL_EXCEPTION_IRQ);
	}
	return Status;
}

void __attribute__((weak)) usb_storage_debug_note_ch9_error(
	const XUsbPs_SetupData *SetupData)
{
	(void)SetupData;
}

void __attribute__((weak)) usb_storage_debug_note_ep0_stall(void)
{
}

void __attribute__((weak)) usb_storage_debug_note_clear_feature_halt(u8 EpNum)
{
	(void)EpNum;
}

void __attribute__((weak)) usb_storage_debug_note_set_address(u16 Address)
{
	(void)Address;
}

void __attribute__((weak)) usb_storage_debug_note_set_configuration(u16 Config)
{
	(void)Config;
}

void __attribute__((weak)) usb_storage_debug_note_descriptor(u8 DescType,
							    u16 RequestLen,
							    u32 ReplyLen)
{
	(void)DescType;
	(void)RequestLen;
	(void)ReplyLen;
}

void __attribute__((weak)) usb_storage_debug_note_ep_send_failure(u8 EpNum,
								  u32 BufferLen,
								  int Status)
{
	(void)EpNum;
	(void)BufferLen;
	(void)Status;
}

/************************** Variable Definitions *****************************/

#ifdef __ICCARM__
#pragma data_alignment = 32
static u8 Response;
#else
static u8 Response ALIGNMENT_CACHELINE;
#endif

static int ValidEndpointRequest(const XUsbPs *usb, const XUsbPs_SetupData *setup)
{
	const u16 address = setup->wIndex;
	if (address & ~0x008FU) return 0;
	unsigned ep = address & 15U;
	if (ep >= usb->DeviceConfig.NumEndpoints) return 0;
	if (setup->bRequest == XUSBPS_REQ_GET_STATUS) {
		if (setup->bmRequestType != 0x82 || setup->wLength != 2 || setup->wValue) return 0;
	} else if (!ep || setup->bmRequestType != 0x02 || setup->wLength ||
		   setup->wValue != XUSBPS_ENDPOINT_HALT) {
		return 0;
	}
	const XUsbPs_Local *local = (const XUsbPs_Local *)usb->UserDataPtr;
	if (ep && (!local || !local->CurrentConfig)) return 0;
	const XUsbPs_EpConfig *cfg = &usb->DeviceConfig.EpCfg[ep];
	return (address & 0x80) ? cfg->In.NumBufs != 0 : cfg->Out.NumBufs != 0;
}

/*****************************************************************************/
/**
* This function handles a Setup Data packet from the host.
*
* @param	InstancePtr is a pointer to XUsbPs instance of the controller.
* @param	SetupData is the structure containing the setup request.
*
* @return
*		- XST_SUCCESS if the function is successful.
*		- XST_FAILURE if an Error occurred.
*
* @note		None.
*
******************************************************************************/
int XUsbPs_Ch9HandleSetupPacket(XUsbPs *InstancePtr,
				XUsbPs_SetupData *SetupData)
{
	int Status = XST_SUCCESS;

#ifdef CH9_DEBUG
	printf("Handle setup packet\n");
#endif

	switch (SetupData->bmRequestType & XUSBPS_REQ_TYPE_MASK) {
		case XUSBPS_CMD_STDREQ:
			XUsbPs_StdDevReq(InstancePtr, SetupData);
			break;

		case XUSBPS_CMD_CLASSREQ:
			XUsbPs_ClassReq(InstancePtr, SetupData);
			break;

		case XUSBPS_CMD_VENDREQ:

#ifdef CH9_DEBUG
			printf("vendor request %x\n", SetupData->bRequest);
#endif
			/* Active USB0 personality gets first refusal (the FT60x
			 * emulation lives entirely on vendor requests). */
			if (usb0_personality_vendor_req(InstancePtr, SetupData,
							&Status)) {
				break;
			}
			Status = XUsbPs_HandleVendorReq(InstancePtr, SetupData);
			break;

		default:
			/* Stall on Endpoint 0 */
#ifdef CH9_DEBUG
			printf("unknown class req, stall 0 in out\n");
#endif
			usb_storage_debug_note_ch9_error(SetupData);
			usb_storage_debug_note_ep0_stall();
			XUsbPs_EpStall(InstancePtr, 0, XUSBPS_EP_DIRECTION_IN |
				       XUSBPS_EP_DIRECTION_OUT);
			break;
	}

	return Status;
}

/*****************************************************************************/
/**
* This function handles a standard device request.
*
* @param	InstancePtr is a pointer to XUsbPs instance of the controller.
* @param	SetupData is a pointer to the data structure containing the
*		setup request.
*
* @return	None.
*
* @note		None.
*
******************************************************************************/
static void XUsbPs_StdDevReq(XUsbPs *InstancePtr,
			     XUsbPs_SetupData *SetupData)
{
	int Status;
	int Error = 0;
	u32 Handler;
	u32 TmpBufferLen = 6;
	u8 *TempPtr;
	XUsbPs_Local	*UsbLocalPtr;

	int ReplyLen;
#ifdef __ICCARM__
#pragma data_alignment = 32
	static u8  	Reply[XUSBPS_REQ_REPLY_LEN];
	static u8 TmpBuffer[10];
#else
	static u8  	Reply[XUSBPS_REQ_REPLY_LEN] ALIGNMENT_CACHELINE;
	static u8 TmpBuffer[10] ALIGNMENT_CACHELINE;
#endif

	TempPtr = (u8 *)&TmpBuffer;

	/* Check that the requested reply length is not bigger than our reply
	 * buffer. This should never happen...
	 */
	if (SetupData->wLength > XUSBPS_REQ_REPLY_LEN ||
	    (SetupData->bRequest == XUSBPS_REQ_GET_STATUS &&
	     (SetupData->wLength != 2 || SetupData->bmRequestType < 0x80 ||
	      SetupData->bmRequestType > 0x82 || SetupData->wValue)) ||
	    ((SetupData->bmRequestType & XUSBPS_STATUS_MASK) == XUSBPS_STATUS_ENDPOINT &&
	     (SetupData->bRequest == XUSBPS_REQ_GET_STATUS ||
	      SetupData->bRequest == XUSBPS_REQ_SET_FEATURE ||
	      SetupData->bRequest == XUSBPS_REQ_CLEAR_FEATURE) &&
	     !ValidEndpointRequest(InstancePtr, SetupData))) {
		Error = 1;
		goto done;
	}

	UsbLocalPtr = (XUsbPs_Local *) InstancePtr->UserDataPtr;

#ifdef CH9_DEBUG
	printf("std dev req %d\n", SetupData->bRequest);
#endif

	switch (SetupData->bRequest) {

		case XUSBPS_REQ_GET_STATUS:

			switch (SetupData->bmRequestType & XUSBPS_STATUS_MASK) {
				case XUSBPS_STATUS_DEVICE:
					/* It seems we do not have to worry about zeroing out the rest
					 * of the reply buffer even though we are only using the first
					 * two bytes.
					 */
					*((u16 *) &Reply[0]) = 0x1; /* Self powered */
					break;

				case XUSBPS_STATUS_INTERFACE:
					*((u16 *) &Reply[0]) = 0x0;
					break;

				case XUSBPS_STATUS_ENDPOINT: {
						u32 Status;
						int EpNum = SetupData->wIndex;

						Status = XUsbPs_ReadReg(InstancePtr->Config.BaseAddress,
									XUSBPS_EPCRn_OFFSET(EpNum & 0xF));

						if (EpNum & 0x80) { /* In EP */
							if (Status & XUSBPS_EPCR_TXS_MASK) {
								*((u16 *) &Reply[0]) = 1;
							} else {
								*((u16 *) &Reply[0]) = 0;
							}
						} else {	/* Out EP */
							if (Status & XUSBPS_EPCR_RXS_MASK) {
								*((u16 *) &Reply[0]) = 1;
							} else {
								*((u16 *) &Reply[0]) = 0;
							}
						}
						break;
					}

				default:
					;
#ifdef CH9_DEBUG
					printf("unknown request for status %x\n", SetupData->bmRequestType);
#endif
			}
			XUsbPs_Ep0GuardedSend(InstancePtr, Reply, SetupData->wLength);
			break;

		case XUSBPS_REQ_SET_ADDRESS:

			/* With bit 24 set the address value is held in a shadow
			 * register until the status phase is acked. At which point it
			 * address value is written into the address register.
			 */
			usb_storage_debug_note_set_address(SetupData->wValue);
			XUsbPs_SetDeviceAddress(InstancePtr, SetupData->wValue);
#ifdef CH9_DEBUG
			printf("Set address %d\n", SetupData->wValue);
#endif
			/* There is no data phase so ack the transaction by sending a
			 * zero length packet.
			 */
			XUsbPs_Ep0GuardedSend(InstancePtr, NULL, 0);
			break;

		case XUSBPS_REQ_GET_INTERFACE:
#ifdef CH9_DEBUG
			printf("Get interface %d/%d/%d\n",
			       SetupData->wIndex, SetupData->wLength,
			       InstancePtr->CurrentAltSetting);
#endif
			Response = (u8)InstancePtr->CurrentAltSetting;

			/* Ack the host */
			XUsbPs_Ep0GuardedSend(InstancePtr, &Response, 1);

			break;

		case XUSBPS_REQ_GET_DESCRIPTOR:
#ifdef CH9_DEBUG
			printf("Get desc %x/%d\n", (SetupData->wValue >> 8) & 0xff,
			       SetupData->wLength);
#endif

			/* Get descriptor type. */
			switch ((SetupData->wValue >> 8) & 0xff) {

				case XUSBPS_TYPE_DEVICE_DESC:
				case XUSBPS_TYPE_DEVICE_QUALIFIER:

					/* Set up the reply buffer with the device descriptor
					 * data.
					 */
					ReplyLen = XUsbPs_Ch9SetupDevDescReply(
							   Reply, XUSBPS_REQ_REPLY_LEN);

					ReplyLen = ReplyLen > SetupData->wLength ?
						   SetupData->wLength : ReplyLen;

					if (((SetupData->wValue >> 8) & 0xff) ==
					    XUSBPS_TYPE_DEVICE_QUALIFIER) {
						Reply[0] = (u8)ReplyLen;
						Reply[1] = (u8)0x6;
						Reply[2] = (u8)0x0;
						Reply[3] = (u8)0x2;
						Reply[4] = (u8)0xFF;
						Reply[5] = (u8)0x00;
						Reply[6] = (u8)0x0;
						Reply[7] = (u8)0x10;
						Reply[8] = (u8)0;
						Reply[9] = (u8)0x0;
					}
					Status = XUsbPs_Ep0GuardedSend(InstancePtr,
								     Reply, ReplyLen);
					usb_storage_debug_note_descriptor(
						(u8)((SetupData->wValue >> 8) & 0xff),
						SetupData->wLength, (u32)ReplyLen);
					if (XST_SUCCESS != Status) {
						usb_storage_debug_note_ep_send_failure(0,
										       (u32)ReplyLen,
										       Status);
						return;
					}
					break;

				case XUSBPS_TYPE_CONFIG_DESC:

					/* Set up the reply buffer with the configuration
					 * descriptor data.
					 */
					ReplyLen = XUsbPs_Ch9SetupCfgDescReply(
							   Reply, XUSBPS_REQ_REPLY_LEN);

#ifdef CH9_DEBUG
					printf("get config %d/%d\n", ReplyLen, SetupData->wLength);
#endif

					ReplyLen = ReplyLen > SetupData->wLength ?
						   SetupData->wLength : ReplyLen;

					Status = XUsbPs_Ep0GuardedSend(InstancePtr,
								     Reply, ReplyLen);
					usb_storage_debug_note_descriptor(
						XUSBPS_TYPE_CONFIG_DESC,
						SetupData->wLength, (u32)ReplyLen);
					if (XST_SUCCESS != Status) {
						usb_storage_debug_note_ep_send_failure(0,
										       (u32)ReplyLen,
										       Status);
						return;
					}
					break;


				case 0x0F: /* BOS descriptor (bcdUSB >= 2.01) */

					/* Only the SDD vendor personality carries a BOS
					 * (for the MS OS 2.0 WinUSB auto-binding); the
					 * storage personality replies 0 and the empty
					 * reply falls through to a stall below. */
					ReplyLen = usb0_personality_bos_desc(
							   Reply, XUSBPS_REQ_REPLY_LEN);
					if (ReplyLen == 0U) {
						XUsbPs_EpStall(InstancePtr, 0,
							       XUSBPS_EP_DIRECTION_IN |
							       XUSBPS_EP_DIRECTION_OUT);
						break;
					}
					ReplyLen = ReplyLen > SetupData->wLength ?
						   SetupData->wLength : ReplyLen;
					Status = XUsbPs_Ep0GuardedSend(InstancePtr,
								     Reply, ReplyLen);
					if (XST_SUCCESS != Status) {
						usb_storage_debug_note_ep_send_failure(0,
										       (u32)ReplyLen,
										       Status);
					}
					break;

				case XUSBPS_TYPE_STRING_DESC:

					/* Set up the reply buffer with the string descriptor
					 * data.
					 */
					ReplyLen = XUsbPs_Ch9SetupStrDescReply(
							   Reply, XUSBPS_REQ_REPLY_LEN,
							   SetupData->wValue & 0xFF);

					ReplyLen = ReplyLen > SetupData->wLength ?
						   SetupData->wLength : ReplyLen;

					Status = XUsbPs_Ep0GuardedSend(InstancePtr,
								     Reply, ReplyLen);
					usb_storage_debug_note_descriptor(
						XUSBPS_TYPE_STRING_DESC,
						SetupData->wLength, (u32)ReplyLen);
					if (XST_SUCCESS != Status) {
						usb_storage_debug_note_ep_send_failure(0,
										       (u32)ReplyLen,
										       Status);
						return;
					}
					break;

#ifdef MOUSE_SIMULATION
				case XUSBPS_TYPE_HID_DESC:

					/* Set up the reply buffer with the HID descriptor
					 * data.
					 */
					ReplyLen = XUsbPs_Ch9SetupHidDescReply(
							   Reply, XUSBPS_REQ_REPLY_LEN);

					ReplyLen = ReplyLen > SetupData->wLength ?
						   SetupData->wLength : ReplyLen;

					Status = XUsbPs_Ep0GuardedSend(InstancePtr,
								     Reply, ReplyLen);
					if (XST_SUCCESS != Status) {
						return;
					}
					break;

				case XUSBPS_TYPE_REPORT_DESC:

					/* Set up the reply buffer with the report descriptor
					 * data.
					 */
					ReplyLen = XUsbPs_Ch9SetupReportDescReply(
							   Reply, XUSBPS_REQ_REPLY_LEN);
#ifdef CH9_DEBUG
					printf("report desc len %d\n", ReplyLen);
#endif

					ReplyLen = ReplyLen > SetupData->wLength ?
						   SetupData->wLength : ReplyLen;

					Status = XUsbPs_Ep0GuardedSend(InstancePtr,
								     Reply, ReplyLen);
					if (XST_SUCCESS != Status) {
						return;
					}
					break;
#endif /* MOUSE_SIMULATION */

				default:
					Error = 1;
					break;
			}
			break;


		case XUSBPS_REQ_SET_CONFIGURATION:

			/*
			 *  allow configuration index 0 and 1.
			 */
			if (((SetupData->wValue & 0xff) != 1 ) && ((SetupData->wValue & 0xff) != 0 )) {
				Error = 1;
				break;
			}

			UsbLocalPtr->CurrentConfig = SetupData->wValue & 0xff;
			usb_storage_debug_note_set_configuration(
				UsbLocalPtr->CurrentConfig);


			/* Call the application specific configuration function to
			 * apply the configuration with the given configuration index.
			 */
			XUsbPs_SetConfiguration(InstancePtr,
						UsbLocalPtr->CurrentConfig);

			if (InstancePtr->AppData != NULL) {
				XUsbPs_SetConfigurationApp(InstancePtr, SetupData);
			}

			/* There is no data phase so ack the transaction by sending a
			 * zero length packet.
			 */
			XUsbPs_Ep0GuardedSend(InstancePtr, NULL, 0);
			break;


		case XUSBPS_REQ_GET_CONFIGURATION:

				XUsbPs_Ep0GuardedSend(InstancePtr,
						    &UsbLocalPtr->CurrentConfig, 1);
			break;


		case XUSBPS_REQ_CLEAR_FEATURE:
			switch (SetupData->bmRequestType & XUSBPS_STATUS_MASK) {
				case XUSBPS_STATUS_ENDPOINT:
					if (SetupData->wValue == XUSBPS_ENDPOINT_HALT) {
						int EpNum = SetupData->wIndex;

						if (usb0_personality_get() == USB0_PERSONALITY_STORAGE &&
						    (EpNum & 15) == 1 && !usb_storage_clear_halt_allowed((u8)EpNum)) {
							XUsbPs_Ep0GuardedSend(InstancePtr, NULL, 0);
							break;
						}

						if (EpNum & 0x80) {	/* In ep */
							XUsbPs_ClrBits(InstancePtr,
								       XUSBPS_EPCRn_OFFSET(EpNum & 0xF),
								       XUSBPS_EPCR_TXS_MASK);
							/* USB 2.0 9.4.5: ClearFeature(ENDPOINT_HALT)
							 * must reinitialize the data toggle to DATA0.
							 * Clearing the stall (TXS) does NOT do this on
							 * ChipIdea; we must pulse the TX toggle-reset
							 * bit. Otherwise the device keeps its old toggle
							 * while the host (which always resets to DATA0
							 * after ClearFeature) is on DATA0 -> every IN
							 * packet is dropped as a retransmission and the
							 * endpoint stalls silently: dTD stays active,
							 * EPRDY stuck, no halt/error bit. This is the
							 * BOT error-recovery path Windows runs after a
							 * bulk hiccup. */
							XUsbPs_SetBits(InstancePtr,
								       XUSBPS_EPCRn_OFFSET(EpNum & 0xF),
								       XUSBPS_EPCR_TXR_MASK);
						} else { /* Out ep */
							if (EpNum == SDDV_EP_DATA && usb0_personality_get() == USB0_PERSONALITY_SDD)
								usb_sdd_service_reset_rx();
							XUsbPs_ClrBits(InstancePtr,
								       XUSBPS_EPCRn_OFFSET(EpNum),
								       XUSBPS_EPCR_RXS_MASK);
							XUsbPs_SetBits(InstancePtr,
								       XUSBPS_EPCRn_OFFSET(EpNum),
								       XUSBPS_EPCR_RXR_MASK);
						}
						if (usb0_personality_get() == USB0_PERSONALITY_STORAGE)
							usb_storage_debug_note_clear_feature_halt((u8)EpNum);
					}
					/* Ack the host ? */
					XUsbPs_Ep0GuardedSend(InstancePtr, NULL, 0);
					break;

				default:
					Error = 1;
					break;
			}

			break;

		case XUSBPS_REQ_SET_FEATURE:
			switch (SetupData->bmRequestType & XUSBPS_STATUS_MASK) {
				case XUSBPS_STATUS_ENDPOINT:
					if (SetupData->wValue == XUSBPS_ENDPOINT_HALT) {
						int EpNum = SetupData->wIndex;

						if (EpNum & 0x80) {	/* In ep */
							XUsbPs_SetBits(InstancePtr,
								       XUSBPS_EPCRn_OFFSET(EpNum & 0xF),
								       XUSBPS_EPCR_TXS_MASK);

						} else { /* Out ep */
							XUsbPs_SetBits(InstancePtr,
								       XUSBPS_EPCRn_OFFSET(EpNum),
								       XUSBPS_EPCR_RXS_MASK);
						}
					}
					/* Ack the host ? */
					XUsbPs_Ep0GuardedSend(InstancePtr, NULL, 0);

					break;
				case XUSBPS_STATUS_DEVICE:
					if (SetupData->wValue == XUSBPS_TEST_MODE) {
						int TestSel = (SetupData->wIndex >> 8) & 0xFF;

						/* Ack the host, the transition must happen
							after status stage and < 3ms */
						XUsbPs_Ep0GuardedSend(InstancePtr, NULL, 0);
						usleep(1000);

						switch (TestSel) {
							case XUSBPS_TEST_J:
							case XUSBPS_TEST_K:
							case XUSBPS_TEST_SE0_NAK:
							case XUSBPS_TEST_PACKET:
							case XUSBPS_TEST_FORCE_ENABLE:
								XUsbPs_SetBits(InstancePtr, \
									       XUSBPS_PORTSCR1_OFFSET, \
									       TestSel << 16);
								break;
							default:
								/* Unsupported test selector */
								break;
						}
					}

					break;
				default:
					Error = 1;
					break;
			}

			break;


		/* For set interface, check the alt setting host wants */
		case XUSBPS_REQ_SET_INTERFACE:

#ifdef CH9_DEBUG
			printf("set interface %d/%d\n", SetupData->wValue, SetupData->wIndex);
#endif
			/* Only ISO supported */
			if (InstancePtr->AppData != NULL)
				XUsbPs_SetInterfaceHandler(
					(XUsbPs *)InstancePtr, SetupData);

			/* Ack the host after device finishes the operation */
			Error = XUsbPs_Ep0GuardedSend(InstancePtr, NULL, 0);
			if (Error) {
#ifdef CH9_DEBUG
				printf("EpBufferSend failed %d\n", Error);
#endif
			}
			break;
		case XUSBPS_REQ_SET_SEL:
#ifdef CH9_DEBUG
			printf("SET SEL \r\n\r");
#endif

			Status = XUsbPs_EpBufferReceive((XUsbPs *)InstancePtr,
							0, &TempPtr, &TmpBufferLen, &Handler);
			if (XST_SUCCESS == Status) {
				/* Return the buffer. */
				XUsbPs_EpBufferRelease(Handler);
			}

			break;

		case XUSBPS_REQ_SET_ISOCH_DELAY:
#ifdef CH9_DEBUG
			printf("SET ISOCH DELAY \r\n\r");
#endif
			break;


		default:
			Error = 1;
			break;
	}

	/* Set the send stall bit if there was an error */
done:
	if (Error) {
#ifdef CH9_DEBUG
		printf("std dev req %d/%d error, stall 0 in out\n",
		       SetupData->bRequest, (SetupData->wValue >> 8) & 0xff);
#endif
		usb_storage_debug_note_ch9_error(SetupData);
		usb_storage_debug_note_ep0_stall();
		XUsbPs_EpStall(InstancePtr, 0, XUSBPS_EP_DIRECTION_IN |
			       XUSBPS_EP_DIRECTION_OUT);
	}
}

/*****************************************************************************/
static int XUsbPs_HandleVendorReq(XUsbPs *InstancePtr, XUsbPs_SetupData *SetupData)
{
	/* Storage defines no vendor requests. */
	usb_storage_debug_note_ch9_error(SetupData);
	usb_storage_debug_note_ep0_stall();
	XUsbPs_EpStall(InstancePtr, 0, XUSBPS_EP_DIRECTION_IN | XUSBPS_EP_DIRECTION_OUT);
	return XST_FAILURE;
}

/****************************************************************************/
/**
 * Set the Config state
 *
 * @param	InstancePtr is a private member of Usb_DevData instance.
 * @param	Flag is the config value.
 *
 * @return	None.
 *
 * @note		None.
 *
 *****************************************************************************/
void XUsbPs_SetConfigDone(void *InstancePtr, u8 Flag)
{
	((XUsbPs *)InstancePtr)->IsConfigDone = Flag;
}

/****************************************************************************/
/**
 * Get the Config state
 *
 * @param	InstancePtr is a private member of Usb_DevData instance.
 *
 * @return	Current configuration value
 *
 * @note		None.
 *
 *****************************************************************************/
u8 XUsbPs_GetConfigDone(void *InstancePtr)
{
	return (((XUsbPs *)InstancePtr)->IsConfigDone);
}
