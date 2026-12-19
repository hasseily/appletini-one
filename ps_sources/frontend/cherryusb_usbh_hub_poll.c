/*
 * Copyright (c) 2022, sakumisu
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "usbh_core.h"
#include "usbh_hub.h"

#include "cherryusb_platform.h"

#undef USB_DBG_TAG
#define USB_DBG_TAG "usbh_hub"
#include "usb_log.h"

#define DEV_FORMAT "/dev/hub%d"

#define HUB_DEBOUNCE_TIMEOUT   1500
#define HUB_DEBOUNCE_STEP      25
#define HUB_DEBOUNCE_STABLE    100
#define DELAY_TIME_AFTER_RESET 200

#define EXTHUB_FIRST_INDEX 2

USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX uint8_t g_hub_buf[CONFIG_USBHOST_MAX_BUS][USB_ALIGN_UP(32, CONFIG_USB_ALIGN_SIZE)];
USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX uint8_t g_hub_intbuf[CONFIG_USBHOST_MAX_BUS][CONFIG_USBHOST_MAX_EXTHUBS + 1][USB_ALIGN_UP((CONFIG_USBHOST_MAX_EHPORTS + 8U) / 8U, CONFIG_USB_ALIGN_SIZE)];

static cherryusb_host_debug_t g_host_debug[CONFIG_USBHOST_MAX_BUS];

extern int usbh_enumerate(struct usbh_hubport *hport);
extern void usbh_hubport_release(struct usbh_hubport *hport);

static const char *speed_table[] = { "error-speed", "low-speed", "full-speed", "high-speed", "wireless-speed", "super-speed", "superplus-speed" };

#if CONFIG_USBHOST_MAX_EXTHUBS > 0
static struct usbh_hub g_hub_class[CONFIG_USBHOST_MAX_EXTHUBS];
static uint32_t g_devinuse = 0;
static uint8_t hub_retries[CONFIG_USBHOST_MAX_EXTHUBS];
static bool hub_stalled[CONFIG_USBHOST_MAX_EXTHUBS];

static struct usbh_hub *usbh_hub_class_alloc(void)
{
    uint8_t devno;

    for (devno = 0; devno < CONFIG_USBHOST_MAX_EXTHUBS; devno++) {
        if ((g_devinuse & (1U << devno)) == 0) {
            g_devinuse |= (1U << devno);
            memset(&g_hub_class[devno], 0, sizeof(struct usbh_hub));
            hub_retries[devno] = 0;
            hub_stalled[devno] = false;
            g_hub_class[devno].index = EXTHUB_FIRST_INDEX + devno;
            return &g_hub_class[devno];
        }
    }
    return NULL;
}

static void usbh_hub_class_free(struct usbh_hub *hub_class)
{
    uint8_t devno = hub_class->index - EXTHUB_FIRST_INDEX;

    if (devno < 32) {
        g_devinuse &= ~(1U << devno);
    }
    memset(hub_class, 0, sizeof(struct usbh_hub));
}

static int _usbh_hub_get_hub_descriptor(struct usbh_hub *hub, uint8_t *buffer)
{
    struct usb_setup_packet *setup;
    int ret;

    setup = hub->parent->setup;

    setup->bmRequestType = USB_REQUEST_DIR_IN | USB_REQUEST_CLASS | USB_REQUEST_RECIPIENT_DEVICE;
    setup->bRequest = USB_REQUEST_GET_DESCRIPTOR;
    setup->wValue = HUB_DESCRIPTOR_TYPE_HUB << 8;

    setup->wIndex = 0;
    setup->wLength = USB_SIZEOF_HUB_DESC;

    ret = usbh_control_transfer(hub->parent, setup, g_hub_buf[hub->bus->busid]);
    if (ret < 0) {
        return ret;
    }
    memcpy(buffer, g_hub_buf[hub->bus->busid], USB_SIZEOF_HUB_DESC);
    return ret;
}

static int _usbh_hub_get_hub_ss_descriptor(struct usbh_hub *hub, uint8_t *buffer)
{
    struct usb_setup_packet *setup;
    int ret;

    setup = hub->parent->setup;

    setup->bmRequestType = USB_REQUEST_DIR_IN | USB_REQUEST_CLASS | USB_REQUEST_RECIPIENT_DEVICE;
    setup->bRequest = USB_REQUEST_GET_DESCRIPTOR;
    setup->wValue = HUB_DESCRIPTOR_TYPE_HUB3 << 8;

    setup->wIndex = 0;
    setup->wLength = USB_SIZEOF_HUB_SS_DESC;

    ret = usbh_control_transfer(hub->parent, setup, g_hub_buf[hub->bus->busid]);
    if (ret < 0) {
        return ret;
    }
    memcpy(buffer, g_hub_buf[hub->bus->busid], USB_SIZEOF_HUB_SS_DESC);
    return ret;
}
#endif

static int _usbh_hub_get_portstatus(struct usbh_hub *hub, uint8_t port, struct hub_port_status *port_status)
{
    struct usb_setup_packet *setup;
    int ret;

    setup = hub->parent->setup;

    setup->bmRequestType = USB_REQUEST_DIR_IN | USB_REQUEST_CLASS | USB_REQUEST_RECIPIENT_OTHER;
    setup->bRequest = HUB_REQUEST_GET_STATUS;
    setup->wValue = 0;
    setup->wIndex = port;
    setup->wLength = 4;

    ret = usbh_control_transfer(hub->parent, setup, g_hub_buf[hub->bus->busid]);
    if (ret < 0) {
        return ret;
    }
    memcpy(port_status, g_hub_buf[hub->bus->busid], 4);
    return ret;
}

static int _usbh_hub_set_feature(struct usbh_hub *hub, uint8_t port, uint8_t feature)
{
    struct usb_setup_packet *setup;

    setup = hub->parent->setup;

    setup->bmRequestType = USB_REQUEST_DIR_OUT | USB_REQUEST_CLASS | USB_REQUEST_RECIPIENT_OTHER;
    setup->bRequest = HUB_REQUEST_SET_FEATURE;
    setup->wValue = feature;
    setup->wIndex = port;
    setup->wLength = 0;

    return usbh_control_transfer(hub->parent, setup, NULL);
}

static int _usbh_hub_clear_feature(struct usbh_hub *hub, uint8_t port, uint8_t feature)
{
    struct usb_setup_packet *setup;

    setup = hub->parent->setup;

    setup->bmRequestType = USB_REQUEST_DIR_OUT | USB_REQUEST_CLASS | USB_REQUEST_RECIPIENT_OTHER;
    setup->bRequest = HUB_REQUEST_CLEAR_FEATURE;
    setup->wValue = feature;
    setup->wIndex = port;
    setup->wLength = 0;

    return usbh_control_transfer(hub->parent, setup, NULL);
}

#if CONFIG_USBHOST_MAX_EXTHUBS > 0
static int _usbh_hub_set_depth(struct usbh_hub *hub, uint16_t depth)
{
    struct usb_setup_packet *setup;

    setup = hub->parent->setup;

    setup->bmRequestType = USB_REQUEST_DIR_OUT | USB_REQUEST_CLASS | USB_REQUEST_RECIPIENT_DEVICE;
    setup->bRequest = HUB_REQUEST_SET_HUB_DEPTH;
    setup->wValue = depth;
    setup->wIndex = 0;
    setup->wLength = 0;

    return usbh_control_transfer(hub->parent, setup, NULL);
}

static int parse_hub_descriptor(struct usb_hub_descriptor *desc, uint16_t length)
{
    (void)length;

    if (desc->bLength != USB_SIZEOF_HUB_DESC) {
        USB_LOG_ERR("invalid device bLength 0x%02x\r\n", desc->bLength);
        return -1;
    } else if (desc->bDescriptorType != HUB_DESCRIPTOR_TYPE_HUB) {
        USB_LOG_ERR("unexpected descriptor 0x%02x\r\n", desc->bDescriptorType);
        return -2;
    } else {
        USB_LOG_DBG("Hub Descriptor:\r\n");
        USB_LOG_DBG("bLength: 0x%02x             \r\n", desc->bLength);
        USB_LOG_DBG("bDescriptorType: 0x%02x     \r\n", desc->bDescriptorType);
        USB_LOG_DBG("bNbrPorts: 0x%02x           \r\n", desc->bNbrPorts);
        USB_LOG_DBG("wHubCharacteristics: 0x%04x \r\n", desc->wHubCharacteristics);
        USB_LOG_DBG("bPwrOn2PwrGood: 0x%02x      \r\n", desc->bPwrOn2PwrGood);
        USB_LOG_DBG("bHubContrCurrent: 0x%02x    \r\n", desc->bHubContrCurrent);
        USB_LOG_DBG("DeviceRemovable: 0x%02x     \r\n", desc->DeviceRemovable);
        USB_LOG_DBG("PortPwrCtrlMask: 0x%02x     \r\n", desc->PortPwrCtrlMask);
    }
    return 0;
}

static int parse_hub_ss_descriptor(struct usb_hub_ss_descriptor *desc, uint16_t length)
{
    (void)length;

    if (desc->bLength < USB_SIZEOF_HUB_SS_DESC) {
        USB_LOG_ERR("invalid device bLength 0x%02x\r\n", desc->bLength);
        return -1;
    } else if (desc->bDescriptorType != HUB_DESCRIPTOR_TYPE_HUB3) {
        USB_LOG_ERR("unexpected descriptor 0x%02x\r\n", desc->bDescriptorType);
        return -2;
    } else {
        USB_LOG_DBG("SuperSpeed Hub Descriptor:\r\n");
        USB_LOG_DBG("bLength: 0x%02x             \r\n", desc->bLength);
        USB_LOG_DBG("bDescriptorType: 0x%02x     \r\n", desc->bDescriptorType);
        USB_LOG_DBG("bNbrPorts: 0x%02x           \r\n", desc->bNbrPorts);
        USB_LOG_DBG("wHubCharacteristics: 0x%04x \r\n", desc->wHubCharacteristics);
        USB_LOG_DBG("bPwrOn2PwrGood: 0x%02x      \r\n", desc->bPwrOn2PwrGood);
        USB_LOG_DBG("bHubContrCurrent: 0x%02x    \r\n", desc->bHubContrCurrent);
        USB_LOG_DBG("DeviceRemovable: 0x%02x     \r\n", desc->DeviceRemovable);
    }
    return 0;
}
#endif

static int usbh_hub_get_portstatus(struct usbh_hub *hub, uint8_t port, struct hub_port_status *port_status)
{
    struct usb_setup_packet roothub_setup;
    struct usb_setup_packet *setup;

    if (hub->is_roothub) {
        setup = &roothub_setup;
        setup->bmRequestType = USB_REQUEST_DIR_IN | USB_REQUEST_CLASS | USB_REQUEST_RECIPIENT_OTHER;
        setup->bRequest = HUB_REQUEST_GET_STATUS;
        setup->wValue = 0;
        setup->wIndex = port;
        setup->wLength = 4;
        return usbh_roothub_control(hub->bus, &roothub_setup, (uint8_t *)port_status);
    } else {
        return _usbh_hub_get_portstatus(hub, port, port_status);
    }
}

int usbh_hub_set_feature(struct usbh_hub *hub, uint8_t port, uint8_t feature)
{
    struct usb_setup_packet roothub_setup;
    struct usb_setup_packet *setup;
    int ret;

    if (hub->is_roothub) {
        setup = &roothub_setup;
        setup->bmRequestType = USB_REQUEST_DIR_OUT | USB_REQUEST_CLASS | USB_REQUEST_RECIPIENT_OTHER;
        setup->bRequest = HUB_REQUEST_SET_FEATURE;
        setup->wValue = feature;
        setup->wIndex = port;
        setup->wLength = 0;

        ret = usbh_roothub_control(hub->bus, setup, NULL);

        if ((feature == HUB_PORT_FEATURE_RESET) && (ret >= 0)) {
            hub->bus->event_handler(hub->bus->busid, hub->index, port, USB_INTERFACE_ANY, USBH_EVENT_DEVICE_RESET);
        }

        return ret;
    } else {
        ret = _usbh_hub_set_feature(hub, port, feature);

        if ((feature == HUB_PORT_FEATURE_RESET) && (ret >= 0)) {
            hub->bus->event_handler(hub->bus->busid, hub->index, port, USB_INTERFACE_ANY, USBH_EVENT_DEVICE_RESET);
        }

        return ret;
    }
}

int usbh_hub_clear_feature(struct usbh_hub *hub, uint8_t port, uint8_t feature)
{
    struct usb_setup_packet roothub_setup;
    struct usb_setup_packet *setup;

    if (hub->is_roothub) {
        setup = &roothub_setup;
        setup->bmRequestType = USB_REQUEST_DIR_OUT | USB_REQUEST_CLASS | USB_REQUEST_RECIPIENT_OTHER;
        setup->bRequest = HUB_REQUEST_CLEAR_FEATURE;
        setup->wValue = feature;
        setup->wIndex = port;
        setup->wLength = 0;
        return usbh_roothub_control(hub->bus, setup, NULL);
    } else {
        return _usbh_hub_clear_feature(hub, port, feature);
    }
}

#if CONFIG_USBHOST_MAX_EXTHUBS > 0
static int usbh_hub_set_depth(struct usbh_hub *hub, uint16_t depth)
{
    struct usb_setup_packet roothub_setup;
    struct usb_setup_packet *setup;

    if (hub->is_roothub) {
        setup = &roothub_setup;
        setup->bmRequestType = USB_REQUEST_DIR_OUT | USB_REQUEST_CLASS | USB_REQUEST_RECIPIENT_DEVICE;
        setup->bRequest = HUB_REQUEST_SET_HUB_DEPTH;
        setup->wValue = depth;
        setup->wIndex = 0;
        setup->wLength = 0;
        return usbh_roothub_control(hub->bus, setup, NULL);
    } else {
        return _usbh_hub_set_depth(hub, depth);
    }
}

static void hub_int_complete_callback(void *arg, int nbytes)
{
    struct usbh_hub *hub = (struct usbh_hub *)arg;

    if (!hub->connected) return;
    unsigned index = hub->index - EXTHUB_FIRST_INDEX;
    if (nbytes >= 0 || nbytes == -USB_ERR_NAK)
        hub_retries[index] = 0;
    else if (++hub_retries[index] > 4)
        return;
    if (nbytes == -USB_ERR_STALL)
        hub_stalled[index] = true;
    if (nbytes > 0 || hub_stalled[index])
        usbh_hub_thread_wakeup(hub);
    else
        usb_osal_timer_start(hub->int_timer);
}

/* Run from the hub poll, outside the completion callback. */
static bool hub_recover_stall(struct usbh_hub *hub)
{
    unsigned index = hub->index - EXTHUB_FIRST_INDEX;
    if (!hub_stalled[index]) return false;

    struct usbh_hubport *port = hub->parent;
    if (!hub->connected || !port->connected) return true;
    if (!port->ep0_urb.hcpriv && !hub->intin_urb.hcpriv) {
        struct usb_setup_packet *setup = port->setup;
        setup->bmRequestType = USB_REQUEST_DIR_OUT | USB_REQUEST_STANDARD | USB_REQUEST_RECIPIENT_ENDPOINT;
        setup->bRequest = USB_REQUEST_CLEAR_FEATURE;
        setup->wValue = USB_FEATURE_ENDPOINT_HALT;
        setup->wIndex = hub->intin->bEndpointAddress;
        setup->wLength = 0;
        int rc = usbh_control_transfer(port, setup, NULL);
        if (rc >= 0) {
            hub_stalled[index] = false;
            hub->intin_urb.data_toggle = 0;
        } else if ((rc == -USB_ERR_NOMEM || rc == -USB_ERR_BUSY) && !port->ep0_urb.hcpriv) {
            /* A control retry after NOMEM sees the stale BUSY code. */
            port->ep0_urb.errorcode = 0;
        }
    }
    if (hub->connected && (!hub_stalled[index] || ++hub_retries[index] <= 4))
        usb_osal_timer_start(hub->int_timer);
    return true;
}

static void hub_int_timeout(void *arg)
{
    struct usbh_hub *hub = (struct usbh_hub *)arg;

    if (!hub->connected) return;
    if (hub_stalled[hub->index - EXTHUB_FIRST_INDEX]) {
        usbh_hub_thread_wakeup(hub);
        return;
    }
    if (hub->intin_urb.hcpriv) return;
    /* Bit zero belongs to the hub. Port 8 needs the next byte. */
    uint32_t bytes = (hub->nports + 8U) / 8U;
    memset(hub->int_buffer, 0, bytes);
    usbh_int_urb_fill(&hub->intin_urb, hub->parent, hub->intin, hub->int_buffer,
                      bytes, 0, hub_int_complete_callback, hub);
    int rc = usbh_submit_urb(&hub->intin_urb);
    if (rc < 0 && !hub->intin_urb.hcpriv) {
        if (rc == -USB_ERR_NOMEM) hub->intin_urb.errorcode = 0;
        hub_int_complete_callback(hub, rc);
    }
}

static int usbh_hub_connect(struct usbh_hubport *hport, uint8_t intf)
{
    struct usb_endpoint_descriptor *ep_desc;
    struct hub_port_status port_status;
    int ret;

    uint8_t nports;
    struct usbh_hub *hub = usbh_hub_class_alloc();
    if (hub == NULL) {
        USB_LOG_ERR("Fail to alloc hub_class\r\n");
        return -USB_ERR_NOMEM;
    }

    hub->hub_addr = hport->dev_addr;
    hub->parent = hport;
    hub->bus = hport->bus;
    hub->speed = hport->speed;

    hport->self = hub;
    hport->config.intf[intf].priv = hub;

    if (hport->depth > HUB_MAX_DEPTH) {
        USB_LOG_ERR("Hub depth(%d) is overflow\r\n", hport->depth);
        return -USB_ERR_INVAL;
    }

    /*
     * Super-Speed hubs need to know their depth to be able to
     * parse the bits of the route-string that correspond to
     * their downstream port number.
     *
     */
    if ((hport->depth != 0) && (hport->speed == USB_SPEED_SUPER)) {
        ret = usbh_hub_set_depth(hub, hport->depth - 1);
        if (ret < 0) {
            USB_LOG_ERR("Unable to set hub depth \r\n");
            return ret;
        }
    }

    /* Get hub descriptor. */
    if (hport->speed == USB_SPEED_SUPER) {
        ret = _usbh_hub_get_hub_ss_descriptor(hub, (uint8_t *)&hub->hub_ss_desc);
        if (ret < 0) {
            return ret;
        }

        parse_hub_ss_descriptor(&hub->hub_ss_desc, USB_SIZEOF_HUB_SS_DESC);
        nports = hub->hub_ss_desc.bNbrPorts;
        hub->powerdelay = hub->hub_ss_desc.bPwrOn2PwrGood * 2;
        hub->tt_think = 0U;
    } else {
        ret = _usbh_hub_get_hub_descriptor(hub, (uint8_t *)&hub->hub_desc);
        if (ret < 0) {
            return ret;
        }

        parse_hub_descriptor(&hub->hub_desc, USB_SIZEOF_HUB_DESC);
        nports = hub->hub_desc.bNbrPorts;
        hub->powerdelay = hub->hub_desc.bPwrOn2PwrGood * 2;
        hub->tt_think = ((hub->hub_desc.wHubCharacteristics & HUB_CHAR_TTTT_MASK) >> 5);
    }

    /* The core still calls disconnect after a failed class connect. */
    if (!nports || nports > sizeof(hub->child) / sizeof(hub->child[0])) {
        USB_LOG_ERR("Invalid hub port count %u\r\n", nports);
        return -USB_ERR_INVAL;
    }
    hub->nports = nports;
    for (uint8_t port = 0; port < hub->nports; port++) {
        hub->child[port].port = port + 1;
        hub->child[port].parent = hub;
        hub->child[port].bus = hport->bus;
    }

    if (hport->device_desc.bDeviceProtocol == HUB_PROTOCOL_MTT) {
        hub->ismtt = 1;
    } else {
        hub->ismtt = 0;
    }

    ep_desc = &hport->config.intf[intf].altsetting[0].ep[0].ep_desc;
    if (ep_desc->bEndpointAddress & 0x80) {
        USBH_EP_INIT(hub->intin, ep_desc);
    } else {
        return -1;
    }

    for (uint8_t port = 0; port < hub->nports; port++) {
        ret = usbh_hub_set_feature(hub, port + 1, HUB_PORT_FEATURE_POWER);
        if (ret < 0) {
            return ret;
        }
    }

    usb_osal_msleep(hub->powerdelay);

    for (uint8_t port = 0; port < hub->nports; port++) {
        ret = usbh_hub_get_portstatus(hub, port + 1, &port_status);
        USB_LOG_DBG("port %u, status:0x%03x, change:0x%02x\r\n", port + 1, port_status.wPortStatus, port_status.wPortChange);
        if (ret < 0) {
            return ret;
        }
    }

    snprintf(hport->config.intf[intf].devname, CONFIG_USBHOST_DEV_NAMELEN, DEV_FORMAT, hub->index);

    USB_LOG_INFO("Register HUB Class:%s\r\n", hport->config.intf[intf].devname);

    hub->int_buffer = g_hub_intbuf[hub->bus->busid][hub->index - 1];

    hub->int_timer = usb_osal_timer_create("hubint_tim", USBH_GET_URB_INTERVAL(hub->intin->bInterval, hport->speed) / 1000, hub_int_timeout, hub, 0);
    if (hub->int_timer == NULL) {
        USB_LOG_ERR("No memory to alloc int_timer\r\n");
        return -USB_ERR_NOMEM;
    }
    hub->connected = true;
    usb_osal_timer_start(hub->int_timer);
    return 0;
}

static int usbh_hub_disconnect(struct usbh_hubport *hport, uint8_t intf)
{
    struct usbh_hubport *child;
    int ret = 0;

    struct usbh_hub *hub = (struct usbh_hub *)hport->config.intf[intf].priv;

    if (hub) {
        hub->connected = false;
        hport->config.intf[intf].priv = NULL;
        hport->self = NULL;
        if (hub->intin_urb.hcpriv) {
            usbh_kill_urb(&hub->intin_urb);
        }

        if (hub->int_timer) {
            usb_osal_timer_delete(hub->int_timer);
        }

        for (uint8_t port = 0; port < hub->nports; port++) {
            child = &hub->child[port];
            usbh_hubport_release(child);
            child->parent = NULL;
        }

        if (hport->config.intf[intf].devname[0] != '\0') {
            USB_LOG_INFO("Unregister HUB Class:%s\r\n", hport->config.intf[intf].devname);
        }

        usbh_hub_class_free(hub);
    }
    return ret;
}
#endif

/* Retry after 1, 2, 4 and 8 seconds, then wait for a physical change. */
struct root_probe {
    uint32_t completed_ms;
    uint8_t failures;
};
static struct root_probe root_probe[CONFIG_USBHOST_MAX_BUS];

static bool root_probe_due(const struct root_probe *probe, uint32_t now)
{
    return probe->failures < 5U &&
           now - probe->completed_ms >= (probe->failures ? 500U << probe->failures : 1000U);
}

static void root_probe_done(struct root_probe *probe, uint32_t now, bool failed)
{
    probe->completed_ms = now;
    if (!failed) probe->failures = 0;
    else if (probe->failures < 5U) probe->failures++;
}

static void usbh_hub_events(struct usbh_hub *hub)
{
    struct usbh_hubport *child;
    struct hub_port_status port_status;
    uint16_t portchange_index;
    uint16_t portstatus;
    uint16_t portchange;
    uint16_t mask;
    uint16_t feat;
    uint8_t speed;
    int ret;
    size_t flags;
    cherryusb_host_debug_t *debug = NULL;

    bool root_attempt = false;
    (void)speed_table;

    if (!hub->connected) {
        return;
    }

#if CONFIG_USBHOST_MAX_EXTHUBS > 0
    if (!hub->is_roothub && hub_recover_stall(hub)) return;
#endif
    if (hub->bus != NULL && hub->bus->busid < CONFIG_USBHOST_MAX_BUS) {
        debug = &g_host_debug[hub->bus->busid];
        debug->event_calls++;
        if (hub->is_roothub) {
            debug->root_event_calls++;
        }
        debug->last_hub_index = hub->index;
        debug->last_hub_is_root = hub->is_roothub ? 1U : 0U;
    }

    flags = usb_osal_enter_critical_section();
    memcpy(&portchange_index, hub->int_buffer, 2);
    hub->int_buffer[0] = 0U;
    hub->int_buffer[1] = 0U;
    usb_osal_leave_critical_section(flags);
    if (debug != NULL) {
        debug->last_portchange_index = portchange_index;
    }

    for (uint8_t port = 0; port < hub->nports; port++) {
        if (cherryusb_ehci_faulted(hub->bus->busid)) return;
        USB_LOG_DBG("Port change:0x%02x\r\n", portchange_index);

        if (!(portchange_index & (1 << (port + 1)))) {
            continue;
        }
        portchange_index &= ~(1 << (port + 1));
        USB_LOG_DBG("Port %d change\r\n", port + 1);
        if (debug != NULL) {
            debug->port_event_count++;
            debug->last_hub_index = hub->index;
            debug->last_hub_is_root = hub->is_roothub ? 1U : 0U;
            debug->last_port = port + 1U;
        }

        /* Read hub port status */
        root_attempt = hub->is_roothub;
        ret = usbh_hub_get_portstatus(hub, port + 1, &port_status);
        if (debug != NULL) {
            debug->last_get_status_ret = ret;
        }
        if (ret < 0) {
            USB_LOG_ERR("Failed to read port %u status, errorcode: %d\r\n", port + 1, ret);
            continue;
        }

        portstatus = port_status.wPortStatus;
        portchange = port_status.wPortChange;
        if (debug != NULL) {
            debug->last_port_status = portstatus;
            debug->last_port_change = portchange;
        }

        USB_LOG_DBG("port %u, status:0x%03x, change:0x%02x\r\n", port + 1, portstatus, portchange);

        child = &hub->child[port];
        if (hub->is_roothub) {
            struct root_probe *probe = &root_probe[hub->bus->busid];
            if (portchange & HUB_PORT_STATUS_C_CONNECTION) probe->failures = 0U;
            root_attempt = (portstatus & HUB_PORT_STATUS_CONNECTION) != 0U;
            if (root_attempt && !child->connected &&
                !(portchange & HUB_PORT_STATUS_C_CONNECTION) &&
                !root_probe_due(probe, cherryusb_baremetal_ms())) root_attempt = false;
        }
        if ((!hub->is_roothub || root_attempt) &&
            (portstatus & HUB_PORT_STATUS_CONNECTION) != 0U &&
            child->connected == false &&
            (portchange & HUB_PORT_STATUS_C_CONNECTION) == 0U) {
            USB_LOG_INFO("Port %u already connected; synthesizing connect change\r\n", port + 1);
            if (debug != NULL) {
                debug->synth_connect_count++;
            }
            port_status.wPortChange |= HUB_PORT_STATUS_C_CONNECTION;
            portchange |= HUB_PORT_STATUS_C_CONNECTION;
        }

        /* First, clear all change bits */
        mask = 1;
        feat = HUB_PORT_FEATURE_C_CONNECTION;
        while (portchange) {
            if (portchange & mask) {
                ret = usbh_hub_clear_feature(hub, port + 1, feat);
                if (debug != NULL) {
                    debug->last_clear_feature_ret = ret;
                }
                if (ret < 0) {
                    USB_LOG_ERR("Failed to clear port %u, change mask:%04x, errorcode:%d\r\n", port + 1, mask, ret);
                    /* Leave this bit for the next hub notification. */
                    break;
                }
                portchange &= (~mask);
            }
            mask <<= 1;
            feat++;
        }

        if (portchange) continue;
        portchange = port_status.wPortChange;

        /* Second, if port changes, debounces first */
        if (portchange & HUB_PORT_STATUS_C_CONNECTION) {
            uint16_t connection = 0;
            uint16_t debouncestable = 0;
            for (uint32_t debouncetime = 0; debouncetime < HUB_DEBOUNCE_TIMEOUT; debouncetime += HUB_DEBOUNCE_STEP) {
                if (cherryusb_ehci_faulted(hub->bus->busid)) return;
                /* Read hub port status */
                ret = usbh_hub_get_portstatus(hub, port + 1, &port_status);
                if (debug != NULL) {
                    debug->last_debounce_ret = ret;
                }
                if (ret < 0) {
                    USB_LOG_ERR("Failed to read port %u status, errorcode: %d\r\n", port + 1, ret);
                    continue;
                }

                portstatus = port_status.wPortStatus;
                portchange = port_status.wPortChange;
                if (debug != NULL) {
                    debug->last_debounce_status = portstatus;
                    debug->last_debounce_change = portchange;
                    debug->last_debounce_stable_ms = debouncestable;
                }

                USB_LOG_DBG("Port %u, status:0x%03x, change:0x%02x\r\n", port + 1, portstatus, portchange);

                if (!(portchange & HUB_PORT_STATUS_C_CONNECTION) &&
                    ((portstatus & HUB_PORT_STATUS_CONNECTION) == connection)) {
                    debouncestable += HUB_DEBOUNCE_STEP;
                    if (debouncestable >= HUB_DEBOUNCE_STABLE) {
                        break;
                    }
                } else {
                    debouncestable = 0;
                    connection = portstatus & HUB_PORT_STATUS_CONNECTION;
                }

                if (portchange & HUB_PORT_STATUS_C_CONNECTION) {
                    usbh_hub_clear_feature(hub, port + 1, HUB_PORT_FEATURE_C_CONNECTION);
                }

                usb_osal_msleep(HUB_DEBOUNCE_STEP);
            }

            /** check if debounce ok */
            if (debug != NULL) {
                debug->last_debounce_stable_ms = debouncestable;
            }
            if (debouncestable < HUB_DEBOUNCE_STABLE) {
                USB_LOG_ERR("Failed to debounce port %u\r\n", port + 1);
                if (debug != NULL) {
                    debug->debounce_fail_count++;
                }
                break;
            }

            /* Last, check connect status */
            if (portstatus & HUB_PORT_STATUS_CONNECTION) {
                hub->bus->event_handler(hub->bus->busid, hub->index, port + 1, USB_INTERFACE_ANY, USBH_EVENT_DEVICE_CONNECTED);

                ret = usbh_hub_set_feature(hub, port + 1, HUB_PORT_FEATURE_RESET);
                if (debug != NULL) {
                    debug->reset_count++;
                    debug->last_set_reset_ret = ret;
                }
                if (ret < 0) {
                    USB_LOG_ERR("Failed to reset port %u, errorcode: %d\r\n", port + 1, ret);
                    continue;
                }

                usb_osal_msleep(DELAY_TIME_AFTER_RESET);
                /* Read hub port status */
                ret = usbh_hub_get_portstatus(hub, port + 1, &port_status);
                if (debug != NULL) {
                    debug->last_post_reset_status_ret = ret;
                }
                if (ret < 0) {
                    USB_LOG_ERR("Failed to read port %u status, errorcode: %d\r\n", port + 1, ret);
                    continue;
                }

                portstatus = port_status.wPortStatus;
                portchange = port_status.wPortChange;
                if (debug != NULL) {
                    debug->last_reset_status = portstatus;
                    debug->last_reset_change = portchange;
                }

                USB_LOG_DBG("Port %u, status:0x%03x, change:0x%02x\r\n", port + 1, portstatus, portchange);

                if (!(portstatus & HUB_PORT_STATUS_RESET) && (portstatus & HUB_PORT_STATUS_ENABLE)) {
                    if (portchange & HUB_PORT_STATUS_C_RESET) {
                        ret = usbh_hub_clear_feature(hub, port + 1, HUB_PORT_FEATURE_C_RESET);
                        if (ret < 0) {
                            USB_LOG_ERR("Failed to clear port %u reset change, errorcode: %d\r\n", port + 1, ret);
                            continue;
                        }
                    }

                    /*
                    * Figure out device speed.  This is a bit tricky because
                    * HUB_PORT_STATUS_POWER_SS and HUB_PORT_STATUS_LOW_SPEED share the same bit.
                    */
                    if (portstatus & HUB_PORT_STATUS_POWER) {
                        if (portstatus & HUB_PORT_STATUS_HIGH_SPEED) {
                            speed = USB_SPEED_HIGH;
                        } else if (portstatus & HUB_PORT_STATUS_LOW_SPEED) {
                            speed = USB_SPEED_LOW;
                        } else {
                            speed = USB_SPEED_FULL;
                        }
                    } else if (portstatus & HUB_PORT_STATUS_POWER_SS) {
                        speed = USB_SPEED_SUPER;
                    } else {
                        USB_LOG_WRN("Port %u does not enable power\r\n", port + 1);
                        continue;
                    }

                    child = &hub->child[port];
                    /** release child sources first */
                    usbh_hubport_release(child);

                    memset(child, 0, sizeof(struct usbh_hubport));
                    child->parent = hub;
                    child->depth = (hub->parent ? hub->parent->depth : 0) + 1;
                    child->connected = true;
                    child->port = port + 1;
                    child->speed = speed;
                    child->bus = hub->bus;
                    child->mutex = usb_osal_mutex_create();
                    USB_ASSERT(child->mutex != NULL);

                    USB_LOG_INFO("New %s device on Bus %u, Hub %u, Port %u connected\r\n", speed_table[speed], hub->bus->busid, hub->index, port + 1);

                    ret = usbh_enumerate(child);
                    if (debug != NULL) {
                        debug->enumerate_count++;
                        debug->last_enumerate_ret = ret;
                    }
                    if (ret < 0) {
                        /** release child sources */
                        usbh_hubport_release(child);
                        USB_LOG_ERR("Port %u enumerate fail\r\n", child->port);
                    }
                } else {
                    child = &hub->child[port];
                    /** release child sources */
                    usbh_hubport_release(child);

                    /** some USB 3.0 ip may failed to enable USB 2.0 port for USB 3.0 device */
                    USB_LOG_WRN("Failed to enable port %u\r\n", port + 1);

                    continue;
                }
            } else {
                child = &hub->child[port];
                /** release child sources */
                usbh_hubport_release(child);
            }
        }
    }

    if (root_attempt)
        root_probe_done(&root_probe[hub->bus->busid], cherryusb_baremetal_ms(),
                        !hub->child[0].connected);

    /* Start next hub int transfer */
    if (!hub->is_roothub && hub->connected) {
        usb_osal_timer_start(hub->int_timer);
    }
}

void usbh_hub_thread_wakeup(struct usbh_hub *hub)
{
    usb_osal_mq_send(hub->bus->hub_mq, (uintptr_t)hub);
}

int usbh_hub_initialize(struct usbh_bus *bus)
{
    struct usbh_hub *hub;

    hub = &bus->hcd.roothub;
    root_probe[bus->busid] = (struct root_probe){0};
    hub->connected = true;
    hub->index = 1;
    hub->is_roothub = true;
    hub->parent = NULL;
    hub->hub_addr = 1;
    hub->nports = CONFIG_USBHOST_MAX_RHPORTS;
    hub->int_buffer = bus->hcd.roothub_intbuf;
    hub->bus = bus;

    bus->hub_mq = usb_osal_mq_create(7);
    if (bus->hub_mq == NULL) {
        USB_LOG_ERR("Failed to create hub mq\r\n");
        return -1;
    }

    bus->hub_sem = usb_osal_sem_create(0);
    if (bus->hub_sem == NULL) {
        USB_LOG_ERR("Failed to create hub sem\r\n");
        usb_osal_mq_delete(bus->hub_mq);
        bus->hub_mq = NULL;
        return -1;
    }

    bus->hub_thread = NULL;
    bus->event_handler(bus->busid, USB_HUB_INDEX_ANY, USB_HUB_PORT_ANY, USB_INTERFACE_ANY, USBH_EVENT_INIT);
    if (usb_hc_init(bus) < 0) {
        USB_LOG_ERR("Failed to init host controller\r\n");
        usb_osal_sem_delete(bus->hub_sem);
        usb_osal_mq_delete(bus->hub_mq);
        bus->hub_sem = NULL;
        bus->hub_mq = NULL;
        return -1;
    }

    hub->int_buffer[0] |= 0x02U;
    usbh_hub_thread_wakeup(hub);
    return 0;
}

int usbh_hub_deinitialize(struct usbh_bus *bus)
{
    struct usbh_hub *hub;
    struct usbh_hubport *hport;

    if (!bus->hub_mq || !bus->hub_sem) {
        return -USB_ERR_INVAL;
    }

    hub = &bus->hcd.roothub;
    for (uint8_t port = 0; port < hub->nports; port++) {
        hport = &hub->child[port];
        usbh_hubport_release(hport);
    }

    usb_hc_deinit(bus);
    usb_osal_sem_delete(bus->hub_sem);
    usb_osal_mq_delete(bus->hub_mq);
    bus->hub_mq = NULL;
    bus->hub_sem = NULL;
    bus->hub_thread = NULL;

    bus->event_handler(bus->busid, USB_HUB_INDEX_ANY, USB_HUB_PORT_ANY, USB_INTERFACE_ANY, USBH_EVENT_DEINIT);

    return 0;
}

void cherryusb_host_poll(uint8_t busid)
{
    struct usbh_bus *bus;
    uintptr_t hub_value;
    struct usbh_hub *hub;
    uint32_t portsc;
    uint32_t now_ms;

    if (busid >= CONFIG_USBHOST_MAX_BUS) {
        return;
    }

    bus = &g_usbhost_bus[busid];
    if (bus->hub_mq == NULL) {
        return;
    }

    g_host_debug[busid].polls++;

    cherryusb_baremetal_osal_poll();
    cherryusb_baremetal_poll_irq();
    if (cherryusb_ehci_faulted(busid)) return;

    hub = &bus->hcd.roothub;
    portsc = cherryusb_usb1_portsc();
    g_host_debug[busid].last_root_portsc = portsc;
    now_ms = cherryusb_baremetal_ms();
    if (!(portsc & 1U) || hub->child[0].connected) root_probe[busid].failures = 0;
    if (hub->connected &&
        hub->nports > 0U &&
        hub->child[0].connected == false &&
        (portsc & 0x00000001U) != 0U) {
        g_host_debug[busid].root_probe_candidates++;
        if (root_probe_due(&root_probe[busid], now_ms)) {
            g_host_debug[busid].root_probe_attempts++;
            g_host_debug[busid].root_probe_synths++;
            hub->int_buffer[0] |= 0x02U;
            usbh_hub_events(hub);
        }
    }

    for (uint8_t i = 0U; i < 8U; ++i) {
        if (cherryusb_ehci_faulted(busid)) return;
        if (usb_osal_mq_recv(bus->hub_mq, &hub_value, 0U) < 0) {
            break;
        }

        hub = (struct usbh_hub *)hub_value;
        if (hub != NULL) {
            g_host_debug[busid].mq_events++;
            usbh_hub_events(hub);
        }
    }
}

void cherryusb_host_debug_snapshot(uint8_t busid, cherryusb_host_debug_t *snapshot)
{
    if (snapshot == NULL) {
        return;
    }

    if (busid >= CONFIG_USBHOST_MAX_BUS) {
        memset(snapshot, 0, sizeof(*snapshot));
        return;
    }

    *snapshot = g_host_debug[busid];
}

void cherryusb_host_debug_note_control(const struct usbh_hubport *hport,
                                       const struct usb_setup_packet *setup,
                                       int ret)
{
    cherryusb_host_debug_t *debug;

    if (hport == NULL || hport->bus == NULL ||
        hport->bus->busid >= CONFIG_USBHOST_MAX_BUS) {
        return;
    }

    debug = &g_host_debug[hport->bus->busid];
    debug->control_count++;
    if (ret < 0) {
        debug->control_fail_count++;
    }
    debug->last_control_ret = ret;
    debug->last_control_dev_addr = hport->dev_addr;
    debug->last_control_speed = hport->speed;
    debug->last_control_ep0_mps = hport->ep0.wMaxPacketSize;
    if (hport->parent != NULL) {
        debug->last_hub_index = hport->parent->index;
    }
    debug->last_port = hport->port;

    if (setup != NULL) {
        debug->last_control_request_type = setup->bmRequestType;
        debug->last_control_request = setup->bRequest;
        debug->last_control_value = setup->wValue;
        debug->last_control_index = setup->wIndex;
        debug->last_control_length = setup->wLength;
    }
}

void cherryusb_host_debug_note_ehci_qtd(uint8_t busid,
                                        uint8_t qtd_index,
                                        uint32_t token,
                                        uint16_t length,
                                        uint16_t remaining)
{
    cherryusb_host_debug_t *debug;

    if (busid >= CONFIG_USBHOST_MAX_BUS) {
        return;
    }

    debug = &g_host_debug[busid];
    debug->ehci_error_count++;
    debug->last_ehci_qtd_index = qtd_index;
    debug->last_ehci_qtd_token = token;
    debug->last_ehci_qtd_pid = (uint8_t)((token >> 8) & 0x03U);
    debug->last_ehci_qtd_length = length;
    debug->last_ehci_qtd_remaining = remaining;
    debug->last_ehci_qtd_actual = (length >= remaining) ?
        (uint16_t)(length - remaining) :
        0U;
}

void cherryusb_host_debug_note_ehci_zlp_babble_ignored(uint8_t busid)
{
    if (busid >= CONFIG_USBHOST_MAX_BUS) {
        return;
    }

    g_host_debug[busid].ehci_zlp_babble_ignored++;
}

void cherryusb_host_debug_note_enum_stage(const struct usbh_hubport *hport,
                                          uint8_t stage)
{
    if (hport == NULL || hport->bus == NULL ||
        hport->bus->busid >= CONFIG_USBHOST_MAX_BUS) {
        return;
    }

    g_host_debug[hport->bus->busid].last_enum_stage = stage;
}

void cherryusb_host_debug_note_class_connect(const struct usbh_hubport *hport,
                                             uint8_t intf,
                                             const char *driver_name,
                                             int ret,
                                             uint8_t started)
{
    cherryusb_host_debug_t *debug;
    const struct usb_interface_descriptor *intf_desc;

    if (hport == NULL || hport->bus == NULL ||
        hport->bus->busid >= CONFIG_USBHOST_MAX_BUS ||
        intf >= CONFIG_USBHOST_MAX_INTERFACES) {
        return;
    }

    debug = &g_host_debug[hport->bus->busid];
    intf_desc = &hport->config.intf[intf].altsetting[0].intf_desc;

    debug->class_connect_count++;
    if (ret < 0) {
        debug->class_connect_fail_count++;
    }
    debug->last_class_ret = ret;
    debug->last_class_driver = driver_name;
    debug->last_class_intf = intf;
    debug->last_class_class = intf_desc->bInterfaceClass;
    debug->last_class_subclass = intf_desc->bInterfaceSubClass;
    debug->last_class_protocol = intf_desc->bInterfaceProtocol;
    debug->last_class_dev_addr = hport->dev_addr;
    debug->last_class_speed = hport->speed;
    debug->last_class_started = started;
}

#if CONFIG_USBHOST_MAX_EXTHUBS > 0
const struct usbh_class_driver hub_class_driver = {
    .driver_name = "hub",
    .connect = usbh_hub_connect,
    .disconnect = usbh_hub_disconnect
};

CLASS_INFO_DEFINE const struct usbh_class_info hub_class_info = {
    .match_flags = USB_CLASS_MATCH_INTF_CLASS,
    .bInterfaceClass = USB_DEVICE_CLASS_HUB,
    .bInterfaceSubClass = 0,
    .bInterfaceProtocol = 0,
    .id_table = NULL,
    .class_driver = &hub_class_driver
};
#endif
