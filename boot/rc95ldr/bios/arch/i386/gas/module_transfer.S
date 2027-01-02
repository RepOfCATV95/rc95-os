/* GNU as implementation of the i386 BIOS module call bridge. */
.intel_syntax noprefix
.code32
#ifdef _WIN32
#define CNAME(x) _##x
#else
#define CNAME(x) x
#endif
.global CNAME(Rc95LdrBiosCallModuleEntry)

CNAME(Rc95LdrBiosCallModuleEntry):
    mov eax, DWORD PTR [esp + 4]
    mov edx, DWORD PTR [esp + 8]
    test eax, eax
    jz .Lbad_entry
    /* The module may be compiled with the i386 SysV stack ABI. */
    push ebp
    mov ebp, esp
    and esp, 0xfffffff0
    sub esp, 12
    push edx
    call eax
    mov esp, ebp
    pop ebp
    ret
.Lbad_entry:
    mov eax, 1
    ret


/* Read the identity-mapped physical byte zero without a C null dereference. */
.global CNAME(Rc95LdrBiosReadPhysicalZero)
CNAME(Rc95LdrBiosReadPhysicalZero):
    xor eax, eax
    movzx eax, byte ptr [eax]
    ret

/* Read the identity-mapped BIOS data-area timer. */
.global CNAME(Rc95LdrBiosReadClockTick)
CNAME(Rc95LdrBiosReadClockTick):
    mov eax, 0x46c
    mov eax, dword ptr [eax]
    ret
