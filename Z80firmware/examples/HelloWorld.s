;--------------------------------------------------------------------------------------------------
; Send "Hello, world!" to the Data line D0~D7.
; In this project, Arduino Nano will read each byte of message.
;--------------------------------------------------------------------------------------------------

        .z80
        org     8000h           ; Start address of this program. 

main:
        di                      ; No interrupt handlers are installed
        ld      hl, message     ; Load address of label 'message' into HL.

send_next:

        ld      a, (hl)         ; Load 1 byte from memory address in HL into A.
        out     (00h), a        ; Write register A to I/O port 00h.

        or      a               ; Test A for zero;  if A == 0 --> sets Z flag to 1.
        jr      z, finished     ; If Z flag == 1 --> jump to label 'finished'.

        inc     hl              ; Increment HL to point to the next byte.
        jr      send_next       ; Jump back to label 'send_next'.

finished:
        jr      finished

message:
        .db     "Hello, world!", 0