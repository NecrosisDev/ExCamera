; 0x18C70 preserves every general-purpose register. Keep that stronger native
; contract while C++ prepares a local projection, then let the native SIMD
; multiply produce both its matrix output and its volatile XMM register state.
;
; XMM: no save is needed. The C++ helper runs before the native routine, and
; 0x18C70 (tools/targets.json multiplyMatrix) is straight-line code that writes
; every volatile XMM register unconditionally (xmm0-xmm3 per row, xmm4/xmm5 from
; [r8], [r8+10h]; xmm6/xmm7 it saves and restores itself), so whatever the
; helper leaves in xmm0-xmm5 is overwritten before the return and a caller sees
; exactly the native state. Its callers were checked as well (capstone over
; Exanima.exe, every path from the return to the next write or call): 112 direct
; call sites (e.g. 0x200B67 in 0x200770, 0x1B88B4 in 0x1B8760, 0x4F93F in
; 0x4F750), no tail jump or address reference. None can read xmm0-xmm5 expecting
; a value from before the call: the native routine has already replaced them in
; the unhooked game too; the only reads before a write found are the merging
; low-lane converts (cvtsi2ss/cvtss2sd), a false dependency on the upper lanes.
option casemap:none

EXTERN excameraPrepareSampleProjection:PROC
EXTERN excameraOriginalMultiplyMatrix:QWORD
PUBLIC excameraMultiplyMatrixHook

.code
excameraMultiplyMatrixHook PROC FRAME
    sub rsp, 098h
    .allocstack 098h
    .endprolog

    mov qword ptr [rsp+060h], rax
    mov qword ptr [rsp+068h], rcx
    mov qword ptr [rsp+070h], rdx
    mov qword ptr [rsp+078h], r8
    mov qword ptr [rsp+080h], r9
    mov qword ptr [rsp+088h], r10
    mov qword ptr [rsp+090h], r11

    ; The first 32 bytes are the Windows x64 call home area. The next 64
    ; bytes hold this invocation's projection and cannot escape this call.
    lea r9, [rsp+020h]
    call excameraPrepareSampleProjection
    test al, al
    jz native_projection
    lea r8, [rsp+020h]
    jmp multiply
native_projection:
    mov r8, qword ptr [rsp+078h]
multiply:
    mov rcx, qword ptr [rsp+068h]
    mov rdx, qword ptr [rsp+070h]
    call qword ptr [excameraOriginalMultiplyMatrix]

    mov rax, qword ptr [rsp+060h]
    mov rcx, qword ptr [rsp+068h]
    mov rdx, qword ptr [rsp+070h]
    mov r8, qword ptr [rsp+078h]
    mov r9, qword ptr [rsp+080h]
    mov r10, qword ptr [rsp+088h]
    mov r11, qword ptr [rsp+090h]
    add rsp, 098h
    ret
excameraMultiplyMatrixHook ENDP
END
