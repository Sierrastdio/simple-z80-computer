; Simple Z80 boot firmware for zasm
;
; Memory map:
;   0000h-7FFFh  28C16 EEPROM (2 KiB mirrored 16 times)
;   8000h-FFFFh  62256 SRAM (32 KiB)
;
; The program image occupies EEPROM offsets 0100h-07FFh and is assembled
; for its SRAM run address at 8000h. The boot routine copies the whole 1.75 KiB
; program region to 8000h and jumps there.

        .z80

ROM_IMAGE       equ     0100h
RAM_IMAGE       equ     8000h

        org     0000h

        
reset:
        di                      ; No interrupt handlers are installed yet
        ld      sp, 0FFFFh      ; Stack in SRAM; grows down from the top

        ; Copy the fixed program region [0100h, 0800h) to SRAM [8000h, 8700h).
        ld      hl, ROM_IMAGE
        ld      de, RAM_IMAGE
        ld      bc, 0700h
        ldir

        jp      RAM_ENTRY

; EEPROM offset 0100h maps to SRAM address 8000h. Assemble the image at its
; SRAM run address; place the resulting bytes at EEPROM offset 0100h.
        org     ROM_IMAGE
        .phase  RAM_IMAGE


RAM_ENTRY:
        di


idle:
        jr      idle

        .dephase
