;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;                               ;
; APPLE II SSC FIRMWARE         ;
;                               ;
;   BY LARRY KENYON             ;
;                               ;
;    -JANUARY 1981-             ;;;;;;;;;;;;;;
;                                            ;
; (C) COPYRIGHT 1981 BY APPLE COMPUTER, INC. ;
;                                            ;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;                               ;
; CF00 SPACE                    ;
;                               ;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

        ORG $CF00

;;;;;;;;
; BOOT ;
;;;;;;;;
BOOT    LDA #$01        ; SMARTPORT FIRMWARE
        STA BANKSET
        JMP BOOT1

PDBOOT  JSR PRODOS
        LDA #$01        ; SMARTPORT FIRMWARE
        STA BANKSET
        JMP BOOT2

;;;;;;;;;;;;;;;;;;
; COMMON HANDLER ;
;;;;;;;;;;;;;;;;;;
COMMON  LDA #$01        ; SMARTPORT FIRMWARE
        STA BANKSET
        JMP SWITCH

;;;;;;;;;;;;;;;
; COMMON QUIT ;
;;;;;;;;;;;;;;;
QUIT    STA BANKCLR
        RTS

;;;;;;;;;;;;;;;;;;;;;;;
; READ 512-BYTE BLOCK ;
;;;;;;;;;;;;;;;;;;;;;;;

RDBLOCK JMP RDBLK1      ; Appletini has an unbanked C8 image so the
                        ; (the a2retronet bank-2/3 page stubs do not
                        ; exist here; BANKSET writes are ignored ROM
                        ; space on this card)

;;;;;;;;;;
; CONFIG ;
;;;;;;;;;;
CFG     RTS             ; a2retronet config tool is not supported
.IF 1-SSC
        .RES $CF2E-*    ; Keep the slot page's BINIT target fixed.
.ENDIF

;;;;;;;;;;;;;;;;;;;;;;;;
; BASIC INITIALIZATION ;
;;;;;;;;;;;;;;;;;;;;;;;;
BINIT   STA BENTER      ; ENTER A2RETRONET BASIC MODE
        BVC NORMIO
        ASL CMDBYTE,X   ; ALWAYS ENABLE COMMANDS
        LSR CMDBYTE,X
        LDA CMDREG,Y    ; JUST HAD A POWER-ON OR PROGRAM RESET?
        AND #$1F
        BNE BINIT1
        LDA #$EF        ; IF SO, GO JOIN INIT IN PROGRESS
        JSR INIT1

BINIT1  CPX CSWH
        BNE FROMIN
        LDA #<OENTRY
        CMP CSWL        ; IF CSW IS ALREADY POINTING TO OENTRY,
        BEQ FROMIN      ;  THEN WE MUST HAVE COME FROM KSW
        STA CSWL        ; OTHERWISE, SET CSW TO OENTRY
FROMOUT CLC             ; INDICATE WE ARE CALLED FOR OUTPUT
        BCC NORMIO      ; <ALWAYS>
FROMIN  CPX KSWH        ; MAKE SURE KSW POINTS HERE
        BNE FROMOUT     ;
        LDA #<IENTRY
        STA KSWL        ; SET UP KSW (NOTE CARRY SET FROM CPX)
;
; BRANCH TO APPROPRIATE BASIC I/O ROUTINE
;
NORMIO  LDA MISCFLG,X   ; SEPARATE CIC MODE FROM OTHERS
        AND #$02        ; NOT ZERO FOR CIC MODE
        PHP             ; SAVE CIC MODE INDICATION
        BCC BOUTPUT
        JMP BINPUT

BOUTPUT LDA STATEFLG,X  ; CHECK FOR AFTER LOWERCASE INPUT
        PHA
        ASL A
        BPL BOUTPUT1    ; SKIP IF NOT
        LDX ZPTEMP
        LDA CHARACTER
        ORA #$20
        STA INBUFF,X    ; RESTORE LOWERCASE IN BUFFER
        STA CHARACTER   ; AND FOR OUTPUT ECHO
        LDX MSLOT
BOUTPUT1 PLA
        AND #$BF        ; ZERO THE FLAG
        STA STATEFLG,X
        PLP             ; RETRIEVE CIC MODE INDICATION
        BEQ BOUTPUT2    ; BRANCH FOR PPC, SIC MODES
        JSR OUTPUT      ; CIC MODE OUTPUT
        JMP CICEXIT     ; FINISH BY CHECKING FOR TERM MODE

BOUTPUT2 JMP SEROUT

;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
; RETURN FROM BASIC ENTRIES ;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
BEXIT   LDA CHARACTER
        STA BLEAVE      ; LEAVE A2RETRONET BASIC MODE
        RTS

.IF 1-SSC
        .RES $CF94-*
; ProDOS issued READ from the slot page. All errors and other hosts
; use the normal status, direct-copy and IIgs DMA paths.
PDWAIT  LDA CTRL
        BPL PDWAIT
        LDA DATA
        STA DPOP
        BEQ PDGOOD
        JMP PDDONE
PDGOOD  JSR RDBLK2
        JMP PDOKAY

; The native CPU executes each bank. An explicit store changes banks,
; leaving A intact when a group of equal bytes spans two banks.
PIOREAD LDA CTRL
        AND #$08
        BEQ PIOSLOW
        PHP
        SEI
        STA $CFF8
        JSR PIOBANK
        JSR PIOTWO
        PLP
        CMP #$01
        BEQ PIOEXIT
PIOSLOW JMP RDBLK1

PIOWRITE LDA CTRL
        AND #$04
        BEQ PIOOLD
        PHP
        SEI
        JSR PIOTWO
        PLP
        CMP #$01
        BEQ PIOEXIT
PIOOLD  JMP WRBLOCK
PIOEXIT RTS

PIOTWO  STA $CFF8
        JSR PIOBANK
        STA $CFF8
        JSR PIOBANK
        STA $CFF8
        LDA $CFF8
        LDY #$00
        RTS
.ENDIF
        .RES $D000-*
