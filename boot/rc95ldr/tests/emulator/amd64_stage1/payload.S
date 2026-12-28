/*
 * PROJECT:    RC95-OS loader tests
 * LICENSE:    GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:    64-bit payload that asserts the state the AMD64 Stage 1 enters it in
 * COPYRIGHT:  Copyright 1997-2028 Republic of CATV 95 <catv95republic@proton.me>
 */
.intel_syntax noprefix
.code64
.global _start
.equ COM1, 0x3f8
_start:                       # entered by "call rax": [rsp] = return address
    mov r15, rsp
    mov r14, rcx
    mov r13, rdi
    lea rbx, [rip + msg_start]
    call puts
    # B95H pointer in RCX and RDI
    cmp r14, 0x6f00
    jne fail
    cmp r13, 0x6f00
    jne fail
    # win64 call-site alignment: rsp+8 (after call pushed ret) must be 16-aligned+8
    test r15, 0xf
    jz fail_align             # at entry rsp%16 must be 8
    mov eax, [0x6f00]
    cmp eax, 0x48353942
    jne fail
    cmp byte ptr [0x6f0a], 1  # ExecutionMode = AMD64
    jne fail
    mov ax, cs
    cmp ax, 8
    jne fail
    mov ax, ss
    cmp ax, 0x10
    jne fail
    mov rax, cr3
    cmp rax, 0x10000
    jne fail
    mov rax, cr4
    and eax, 0x620
    cmp eax, 0x620
    jne fail
    test rax, 0x1000          # LA57 clear
    jnz fail
    mov ecx, 0xC0000080
    rdmsr
    and eax, 0xD00            # LME is implied by LMA; need LMA(400) NXE(800) LME(100)
    cmp eax, 0xD00
    jne fail
    mov rax, cr0
    mov rcx, 0x80010023
    and rax, rcx
    cmp rax, rcx
    jne fail
    # SSE usable
    movaps xmm0, xmm1
    pxor xmm2, xmm2
    # empty IDT
    sub rsp, 16
    sidt [rsp]
    cmp word ptr [rsp], 0
    jne fail
    add rsp, 16
    # page-table policy: walk PT0 at 0x16000
    mov rsi, 0x16000
    mov rax, [rsi + 8*0x20]   # conventional page: RW NX
    mov rdx, 0x8000000000020003
    and rax, ~0x60
    cmp rax, rdx
    jne fail
    mov rax, [rsi + 8*0x8]    # Stage-1 window page: R/O X
    and rax, ~0x60
    cmp rax, 0x8001
    jne fail
    mov rax, [rsi + 8*0x100]  # payload page: RWX
    and rax, ~0x60
    cmp rax, 0x100003
    jne fail
    mov rax, 0x12000
    mov rax, [rax + 8*5]      # PD0[5]: 2MiB leaf at 10 MiB
    and rax, ~0x60
    cmp rax, 0xA00083
    jne fail
    mov rax, 0x15000
    mov rax, [rax + 8*511]    # PD3[511]: last 2MiB below 4GiB
    mov rdx, 0xFFE00083
    and rax, ~0x60
    cmp rax, rdx
    jne fail
    # high memory reachable: write/read 3.5 GiB? only if RAM; touch 64 MiB
    mov dword ptr [0x4000000], 0x1234abcd
    cmp dword ptr [0x4000000], 0x1234abcd
    jne fail
    # GDT contents
    mov rax, 0x17000
    mov rdx, 0x00AF9A000000FFFF
    cmp [rax+8], rdx
    jne fail
    lea rbx, [rip + msg_ok]
    call puts
    mov dx, 0xf4
    mov al, 0x10               # qemu exit status (0x10<<1)|1 = 33
    out dx, al
1:  hlt
    jmp 1b
fail_align:
    lea rbx, [rip + msg_align]
    jmp 2f
fail:
    lea rbx, [rip + msg_fail]
2:  call puts
    mov dx, 0xf4
    mov al, 0x01
    out dx, al
3:  hlt
    jmp 3b
puts:
    mov dx, COM1
1:  mov al, [rbx]
    test al, al
    jz 2f
    out dx, al
    inc rbx
    jmp 1b
2:  ret
msg_start: .asciz "S1LM: entered 64-bit payload\n"
msg_ok:    .asciz "S1LM PASS\n"
msg_fail:  .asciz "S1LM FAIL\n"
msg_align: .asciz "S1LM FAIL (stack alignment)\n"
