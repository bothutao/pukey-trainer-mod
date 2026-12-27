; v0.28.0 — write-before Lua override thunks.
;
; The injected hook cave jumps here with the value the game is about to store in
; EAX. We pass (side, original) to the C++ helper LuaDrinkPreValue(side, original)
; and return its result in EAX. That result is what the cave then writes through
; the original `mov [rsi+0x124], eax` instruction.
;
; Win64 ABI: RCX=side, EDX=original. We must preserve every other register the
; game may still be using (volatile + non-volatile alike) and XMM0..XMM5, since
; the hook site is in the middle of arbitrary game code. EAX is the only
; register the caller expects to be replaced.
OPTION CASEMAP:NONE
PUBLIC LuaDrinkPreThunkPlayer
PUBLIC LuaDrinkPreThunkOther
EXTERN LuaDrinkPreValue:PROC

.code
LuaDrinkPreThunkPlayer PROC
    push rdx
    push rcx
    mov edx, eax
    xor ecx, ecx
    jmp LuaDrinkPreCommon
LuaDrinkPreThunkPlayer ENDP

LuaDrinkPreThunkOther PROC
    push rdx
    push rcx
    mov edx, eax
    mov ecx, 1
    jmp LuaDrinkPreCommon
LuaDrinkPreThunkOther ENDP

LuaDrinkPreCommon PROC
    push r8
    push r9
    push r10
    push r11
    push rbx
    mov rbx, rsp
    and rsp, -16
    sub rsp, 128
    movdqu xmmword ptr [rsp+32], xmm0
    movdqu xmmword ptr [rsp+48], xmm1
    movdqu xmmword ptr [rsp+64], xmm2
    movdqu xmmword ptr [rsp+80], xmm3
    movdqu xmmword ptr [rsp+96], xmm4
    movdqu xmmword ptr [rsp+112], xmm5
    call LuaDrinkPreValue
    movdqu xmm0, xmmword ptr [rsp+32]
    movdqu xmm1, xmmword ptr [rsp+48]
    movdqu xmm2, xmmword ptr [rsp+64]
    movdqu xmm3, xmmword ptr [rsp+80]
    movdqu xmm4, xmmword ptr [rsp+96]
    movdqu xmm5, xmmword ptr [rsp+112]
    mov rsp, rbx
    pop rbx
    pop r11
    pop r10
    pop r9
    pop r8
    pop rcx
    pop rdx
    ret
LuaDrinkPreCommon ENDP

END
