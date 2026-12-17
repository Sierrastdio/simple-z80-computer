; Send "Hello, world!" and a zero terminator to the Nano I/O monitor.
; The Nano buffers the complete message and alternates whole-message views.

        .z80
        org     8000h

main:
        di                      ; No interrupt handlers are installed
        ld      hl, message

send_next:
        ld      a, (hl)
        out     (00h), a
        or      a               ; The zero byte marks the end of the message
        jr      z, finished
        inc     hl
        jr      send_next

finished:
        jr      finished        ; Nano drains the buffered message

message:
        .db     "Hello, world!", 0
