;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;                                                                                ;
; MIT License                                                                    ;
;                                                                                ;
; Copyright (c) 2024 Oliver Schmidt (https://a2retro.de/)                        ;
;                                                                                ;
; Permission is hereby granted, free of charge, to any person obtaining a copy   ;
; of this software and associated documentation files (the "Software"), to deal  ;
; in the Software without restriction, including without limitation the rights   ;
; to use, copy, modify, merge, publish, distribute, sublicense, and/or sell      ;
; copies of the Software, and to permit persons to whom the Software is          ;
; furnished to do so, subject to the following conditions:                       ;
;                                                                                ;
; The above copyright notice and this permission notice shall be included in all ;
; copies or substantial portions of the Software.                                ;
;                                                                                ;
; THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR     ;
; IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,       ;
; FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE    ;
; AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER         ;
; LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,  ;
; OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE  ;
; SOFTWARE.                                                                      ;
;                                                                                ;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;
;                               ;
; C800 SPACE                    ;
;                               ;
;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;

        ORG $C800

        DFB $00         ; B/C OF RTS OFFSET

;;;;;;;;;;;;;;;;;;;
; PRODOS COMMANDS ;
;;;;;;;;;;;;;;;;;;;
PDSTS   ; EXECUTE AND GET RETURN CODE
        JSR RETCODE
        BNE PDDONE      ; ERROR?

        LDX DATA        ; SIZE LO
        STA DPOP
        LDY DATA        ; SIZE HI
        STA DPOP
PDOKAY  LDA #$00        ; SUCCESS
PDDONE  CMP #$01        ; SUCCESS?
        JMP QUIT

PDRD    ; EXECUTE AND GET RETURN CODE
        JSR RETCODE
        BNE PDDONE      ; ERROR?

        ; READ BLOCK
        JSR RDBLK2
        JMP PDOKAY

PDWR    ; WRITE BLOCK
        LDA #$81        ; vTW ProDOS write preflight family
        JSR WRPREP

        ; EXECUTE AND GET RETURN CODE
        JSR RETCODE
        CMP #$01        ; SUCCESS?
        JMP QUIT

;;;;;;;;;;;;;;;;;;;;;;
; SMARTPORT COMMANDS ;
;;;;;;;;;;;;;;;;;;;;;;
READ    ; CHARACTER READ AND STATUS BOTH RETURN A LENGTH-PREFIXED BUFFER
STATUS  ; EXECUTE AND GET STATUS
        JSR GETSTS
        BEQ STATOK      ; SUCCESS -> READ STATUS LIST
        JMP RETURN      ; ERROR. Long jump: RETURN is >127 bytes ahead, out
                        ; of BNE range (this branch silently wrapped into
                        ; slot-ROM padding and hung A2Desktop's device scan).

STATOK  ; READ STATUS LIST SIZE
        LDA DATA
        STA DPOP
        STA SIZEL
        LDA DATA
        STA DPOP
        STA SIZEH

        ; READ STATUS LIST
        LDY #$02        ; OFFSET OF STATUS LIST ADDRESS
        JSR SETADDR
        JSR RDBUF
        LDX SIZEL
        LDY SIZEH
        JMP RETURN

READBL  ; EXECUTE AND GET STATUS
        JSR GETSTS
        BNE RETURN      ; ERROR?

        ; READ BLOCK
        LDY #$02        ; OFFSET OF BUFFER ADDRESS
        JSR SETADDR
        JSR RDBLK2
        JMP RETURN

WRITEBL ; WRITE BLOCK
        LDY #$02        ; OFFSET OF BUFFER ADDRESS
        JSR SETADDR
        LDA #$82        ; vTW SmartPort write preflight family
        JSR WRPREP
        ; FALL THROUGH

FORMAT  ; EXECUTE AND GET STATUS
        JSR GETSTS
        JMP RETURN

CONTROL ; WRITE CONTROL LIST
        LDY #$02        ; OFFSET OF CONTROL LIST ADDRSS
        JSR SETADDR
        LDY #$00        ; OFFSET OF CONTROL LIST SIZE
        JSR SETSIZE
        LDA SIZEL
        CLC
        ADC #$02        ; ADD SIZE OF CONTROL LIST SIZE
        STA SIZEL
        BCC NOINC
        INC SIZEH
NOINC   JSR WRBUF
        ; FALL THROUGH

INIT    ; FALL THROUGH

OPEN    ; FALL THROUGH

CLOSE   ; EXECUTE AND GET STATUS
        JSR GETSTS
        JMP RETURN

WRITE   ; WRITE BUFFER
        LDY #$04        ; OFFSET OF BYTE COUNT
        JSR SETSIZE
        LDY #$02        ; OFFSET OF BUFFER ADDRESS
        JSR SETADDR
        JSR WRBUF

        ; EXECUTE AND GET STATUS
        JSR GETSTS
        ; FALL THROUGH

RETURN  ; RESTORE ZEROPAGE LOCATIONS
        PLA
        STA ADDRL
        PLA
        STA ADDRH
        PLA
        STA SIZEL
        PLA
        STA SIZEH
        PLA             ; STATUS
        CMP #$01        ; SET CARRY
        JMP QUIT

;;;;;;;;;;;;;;;;;;
; HANDLER SWITCH ;
;;;;;;;;;;;;;;;;;;
SWITCH  BCC PRODOS
        JMP SMARTPORT

;;;;;;;;;;;;;;;;;;
; PRODOS HANDLER ;
;;;;;;;;;;;;;;;;;;
PRODOS: ; WRITE PARAMETERS
        LDX CMD
        CPX #$03
        BCC PDVALID
        LDA #$01        ; BAD COMMAND, CARRY SET BY CPX
        JMP QUIT
PDVALID LDX #$00        ; CMD THROUGH BLOCKH ARE CONTIGUOUS
PDARGS  LDA CMD,X
        STA DATA
        INX
        CPX #$06
        BCC PDARGS
        LDX CMD

PDDISP  ; DISPATCH COMMAND
        LDA #>$C800
        PHA
        LDA PDCMD,X
        PHA
        RTS

PDCMD   DFB <PDSTS-1, <PDRD-1, <PDWR-1

;;;;;;;;;;;;;;;;;;;;;
; SMARTPORT HANDLER ;
;;;;;;;;;;;;;;;;;;;;;
SMARTPORT:
        ; SAVE ZEROPAGE LOCATIONS AND RESERVE STATUS SLOT
        TSX
        LDA #$01        ; BADCMD UNTIL GETSTS REPLACES IT
        PHA
        LDY #$03
SAVE    LDA ADDRL,Y
        PHA
        DEY
        BPL SAVE

        ; GET ADDRESS OF PARAMETERS AND ADJUST STACK
        CLC
        INX
        LDA $0100,X
        STA ADDRL
        ADC #<$0003     ; SIZE OF PARAMETERS
        STA $0100,X
        INX
        LDA $0100,X
        STA ADDRH
        ADC #>$0003     ; SIZE OF PARAMETERS
        STA $0100,X

        ; CHECK BEFORE PUSHING THE RETURN ADDRESS OR WRITING THE FIFO
        LDY #$01
        LDA (ADDRL),Y
        CMP #$0A
        BCC SPVALID
        JMP RETURN
SPVALID TAX
        LDA #>$C800
        PHA
        LDA SPCMD,X
        PHA

        ; WRITE COMMAND NUMBER
        STX DATA

        ; GET COMMAND LIST ADDRESS
        LDY #$01+$01    ; PUSH OFFSET + OFFSET OF COMMAND LIST ADDRESS
        JSR SETADDR

        ; WRITE COMMAND LIST
        LDA #<$0009     ; SIZE OF LARGEST COMMAND LIST
        STA SIZEL
        LDA #>$0009     ; SIZE OF LARGEST COMMAND LIST
        STA SIZEH
        JSR WRBUF

        ; DISPATCH COMMAND
        RTS

SPCMD   DFB <STATUS-1, <READBL-1, <WRITEBL-1, <FORMAT-1, <CONTROL-1
        DFB <INIT  -1, <OPEN  -1, <CLOSE  -1, <READ  -1, <WRITE  -1

;;;;;;;;;
; UTILS ;
;;;;;;;;;
SETSIZE ; SET 16-BIT BUFFER SIZE
        LDA (ADDRL),Y
        STA SIZEL
        INY
        LDA (ADDRL),Y
        STA SIZEH
        RTS

SETADDR ; SET BUFFER ADDRESS
        LDA (ADDRL),Y
        TAX
        INY
        LDA (ADDRL),Y
        STA ADDRH
        STX ADDRL
        RTS

GETSTS  ; EXECUTE SMARTPORT COMMAND AND GET STATUS
        LDA #$02        ; SMARTPORT
        JSR WRCMD

        ; SAVE STATUS IN STACK SLOT
        TSX
        TAY
        TXA
        CLC
        ADC #$07        ; OFFSET OF STACK SLOT
        TAX
        TYA
        STA $0100,X
        RTS

RETCODE ; EXECUTE PRODOS COMMAND AND GET RETURN CODE
        LDA #$01        ; PRODOS
        ; FALL THROUGH

WRCMD   ; WRITE COMMAND REG AND READ RESPONSE
        STA CTRL
WAIT    LDA CTRL
        BPL WAIT
        LDA DATA
        STA DPOP
        RTS

RDBUF   ; READ BUFFER
        LDY #$00
        LDX SIZEH
        BEQ RDREST
RDFULL  JSR RDPAGE
        INC ADDRH
        DEX
        BNE RDFULL
RDREST  LDX SIZEL
        BEQ RDDONE
RDMORE  LDA DATA
        STA DPOP
        STA (ADDRL),Y
        INY
        DEX
        BNE RDMORE
RDDONE  RTS

WRBUF   ; WRITE BUFFER
        LDY #$00
        LDX SIZEH
        BEQ WRREST
WRFULL  JSR WRPAGE
        INC ADDRH
        DEX
        BNE WRFULL
WRREST  LDX SIZEL
        BEQ WRDONE
WRMORE  LDA (ADDRL),Y
        STA DATA
        INY
        DEX
        BNE WRMORE
WRDONE  RTS

RDBLK1  ; READ 512-BYTE BLOCK (in-bank; CF00 RDBLOCK jumps here)
        LDY #$00
        JSR RDPAGE
        INC ADDRH
RDPAGE  LDA DATA
        STA DPOP
        STA (ADDRL),Y
        INY
        BNE RDPAGE
        RTS

RDBLK2  ; vTW may have copied the whole payload directly into shadow RAM
        BIT CTRL        ; V=1 only for a completed direct-copy response
        BVS RDDIRECT
        LDA CTRL
        AND #$10
        BEQ RDPIO
        LDA #$D1        ; response to main RAM
        JSR GSDMA
        BEQ RDDIRECT
RDPIO
        JMP PIOREAD
RDDIRECT
        RTS

WRPREP  ; vTW may read a proven-safe source block straight from shadow RAM
        PHA
        LDA CTRL
        AND #$20        ; private fast-port marker; always clear on native bus
        BEQ WRNATIVE
        PLA
        JSR WRCMD       ; save command prefix and ask PS to map the source
        BIT CTRL
        BVS WRDIRECT    ; PS accepted a direct source; send no payload
        JMP WRBLOCK
WRNATIVE
        PLA
        LDA CTRL
        AND #$10
        BEQ WRPIO
        LDA #$D2        ; main RAM to command FIFO
        JSR GSDMA
        BEQ WRDIRECT
WRPIO
        JMP PIOWRITE
WRDIRECT
        RTS

WRBLOCK ; WRITE 512-BYTE BLOCK
        LDY #$00
        JSR WRPAGE
        INC ADDRH
WRPAGE  LDA (ADDRL),Y
        STA DATA
        INY
        BNE WRPAGE
        RTS

; B1 IIgs with either CPU. Keep its DMA bank at zero across all
; bursts. The card leaves both FIFO positions intact on a failed transfer.
GSDMA   PHP
        SEI
        TAX
        LDA $C068
        AND #$30        ; RAMRD / RAMWRT may redirect the CPU copy
        BNE GSEXIT
        LDA $C037
        PHA
        LDA #$00
        STA $C037
        LDA $C037
        BNE GSREST
        LDA ADDRL
        STA $CFF3
        LDA ADDRH
        STA $CFF4
        STX $CFF5
GSPOLL  LDA $CFF5
        BMI GSPOLL
        EOR #$01        ; only an explicit success can skip the CPU copy
        TAX
GSREST  PLA
        STA $C037
GSEXIT  PLP
        TXA             ; zero on success, nonzero retries the CPU copy
        RTS

;;;;;;;;;;;;;;;;
; BOOT HANDLER ;
;;;;;;;;;;;;;;;;
BOOT1   LDX #$FF
RETRY   LDA KBD
        BMI HAVEKEY
        INX
        STX DATA
        LDA #$40        ; CONFIG
        JSR WRCMD
        BNE DOBOOT
        LDA DATA
        STA DPOP
        STA $07F7
        BNE RETRY       ; ALWAYS
HAVEKEY STA KBDSTRB
        CLV             ; NO ERROR TEXT
        CMP #'C'+$80
        BEQ DOCFG
        CMP #'c'+$80
        BEQ DOCFG
        CMP #'N'+$80
        BEQ DONE
        CMP #'n'+$80
        BEQ DONE
        CMP #'1'+$80
        BCC DOBOOT
        CMP #'9'+$80
        BCS DOBOOT
        LDY #$64        ; SET BOOT
        STY DATA
        STA DATA
        LDA #$40        ; CONFIG
        JSR WRCMD
        BEQ DOBOOT
        BNE RETRY       ; ALWAYS

DOCFG   JSR CFGHDLR

DOBOOT  LDX #$01
        STX CMD
        LDA MSLOT
        ASL
        ASL
        ASL
        ASL
        STA UNIT        ; DRIVE 1
        DEX
        STX ADDRL
        LDA #>$0800
        STA ADDRH
        STX BLOCKL
        STX BLOCKH
        JMP PDBOOT      ; CALL PRODOS HANDLER

BOOT2   BIT ERRTEXT     ; "SEV" -> ERROR TEXT
        BCS DONE
        LDX $0800       ; NUMBER OF DISK II SECTORS TO READ
        DEX
        BNE DONE        ; ... MUST BE 1
        LDA $0801       ; FIRST OPCODE
        BEQ DONE        ; ... MUSTN'T BE BRK
        LDA #>($0801-1)
        PHA
        LDA #<($0801-1)
        PHA
        LDX UNIT
        JMP QUIT        ; GO FOR IT

DONE    LDA LOC0        ; POTENTIAL AUTOSTART SCAN ROM PTR LO
        BNE EXIT        ; ... MUST POINT TO A SLOT ROM START
        LDA LOC1        ; POTENTIAL AUTOSTART SCAN ROM PTR HI
        CMP MSLOT
        BNE EXIT        ; ... MUST POINT TO CURRENT SLOT ROM
        LDA #>(SLOOP-1)
        PHA
        LDA #<(SLOOP-1)
        PHA
        JMP QUIT        ; LOOKS LIKE AUTOSTART SCAN SO CONTINUE SCAN

EXIT    PHP             ; SAVE V
        JSR SETSCR
        JSR SETKBD
        JSR SETTXT
        JSR HOME
        PLP             ; RESTORE V
        BVC COLD
        LDX #$08        ; 'HDD ERROR'
ERR     LDA ERRTEXT,X
        JSR COUT
        DEX
        BPL ERR
COLD    LDA #>(BASIC-1)
        PHA
        LDA #<(BASIC-1)
        PHA
        JMP QUIT

ERRTEXT DFB 'R'|$80, 'O'|$80, 'R'|$80, 'R'|$80, 'E'|$80, ' '|$80, 'D'|$80, 'D'|$80, 'H'|$80

;;;;;;;;;;;;;;;;;;
; CONFIG HANDLER ;
;;;;;;;;;;;;;;;;;;
CFGHDLR STA $C051       ; TEXT
        STA $C054       ; PAGE 1
        LDA $FBB3
        CMP #$38        ; APPLE ][
        BEQ UPPER
        CMP #$EA        ; APPLE ][+
        BEQ UPPER
        LDA $FBC0
        CMP #$EA        ; APPLE //e
        BEQ UPPER
        LDA $C01E       ; CHARSET?
        PHA
        STA $C00F       ; ALT CHARSET
        LDA $C01F       ; COLS?
        PHA
        STA $C00C       ; 40 COLS
        LDA #$66        ; LOWERCASE
        PHP
        BNE LOOP        ; ALWAYS
UPPER   PHP
        LDA #$65        ; UPPERCASE

LOOP    STA DATA
        LDA #$40        ; CONFIG
        JSR WRCMD
        BNE SCRN        ; QUIT?

        PLP
        BEQ NOCHAR
        PLA             ; COLS
        BPL NOCOLS      ; 40 COLS?
        STA $C00D       ; 80 COLS
NOCOLS  PLA             ; CHARSET
        BMI NOCHAR      ; ALT CHARSET?
        STA $C00E       ; PRI CHARSET
NOCHAR  JSR HOME
        RTS

SCRN    LDX #$00
LINE    TXA
        JSR BASCALC
        LDY #$00
CHAR    LDA DATA
        STA DPOP
        STA (BASL),Y
        INY
        CPY #$28        ; COLS
        BCC CHAR
        INX
        CPX #$18        ; ROWS
        BCC LINE

GETKEY  LDA KBD
        BPL GETKEY
        STA KBDSTRB
        BMI LOOP

        ; While idle even a declined bank request returns safely.
        .RES $CB80-*
PIOBANK RTS
        .RES $CF00-*
