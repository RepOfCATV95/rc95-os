; MASM twin of gas/paging_switch.S.
; ML64 cannot encode mixed 32/64-bit instruction streams directly.
; Generated from GNU as --64 and objcopy -O binary -j .text.
; 177 bytes, no relocations. Same entry ABI and caller prerequisites.
IMAGE SEGMENT ALIGN(16) 'CODE'
PUBLIC Rc95LdrPagingSwitchStart
PUBLIC Rc95LdrPagingSwitchEnd
Rc95LdrPagingSwitchStart LABEL BYTE
    DB 0FAh, 00Fh, 020h, 0E0h, 0A9h, 000h, 000h, 002h, 000h, 075h, 074h, 0F7h, 0C6h, 000h, 000h, 002h
    DB 000h, 075h, 06Ch, 0F7h, 0C6h, 020h, 000h, 000h, 000h, 074h, 064h, 085h, 0FFh, 074h, 060h, 0F7h
    DB 0C7h, 0FFh, 00Fh, 000h, 000h, 075h, 058h, 048h, 089h, 0C8h, 048h, 0C1h, 0E8h, 020h, 075h, 04Fh
    DB 085h, 0C9h, 074h, 04Bh, 0F7h, 0C6h, 000h, 010h, 000h, 000h, 074h, 026h, 049h, 089h, 0D0h, 049h
    DB 089h, 0C9h, 031h, 0C0h, 00Fh, 0A2h, 083h, 0F8h, 007h, 072h, 034h, 0B8h, 007h, 000h, 000h, 000h
    DB 031h, 0C9h, 00Fh, 0A2h, 0F7h, 0C1h, 000h, 000h, 001h, 000h, 074h, 023h, 04Ch, 089h, 0C2h, 04Ch
    DB 089h, 0C9h, 048h, 089h, 0D0h, 048h, 0C1h, 0E8h, 020h, 075h, 014h, 085h, 0D2h, 074h, 010h, 048h
    DB 089h, 0CCh, 052h, 048h, 08Dh, 005h, 009h, 000h, 000h, 000h, 06Ah, 008h, 050h, 048h, 0CBh, 0FAh
    DB 0F4h, 0EBh, 0FCh, 00Fh, 020h, 0C0h, 025h, 0FFh, 0FFh, 0FFh, 07Fh, 00Fh, 022h, 0C0h, 00Fh, 022h
    DB 0E6h, 00Fh, 022h, 0DFh, 00Fh, 020h, 0C0h, 00Dh, 000h, 000h, 000h, 080h, 00Fh, 022h, 0C0h, 0E8h
    DB 000h, 000h, 000h, 000h, 058h, 005h, 00Ah, 000h, 000h, 000h, 06Ah, 018h, 050h, 0CBh, 058h, 0FFh
    DB 0E0h
Rc95LdrPagingSwitchEnd LABEL BYTE
IMAGE ENDS
END
