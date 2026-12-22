; GTA VI PPSA38500 01.002.001. Payload FOV scale, separate for third and first person.
; Assemble with nasm -f bin fov.asm -o fov.bin (and fov_fp.asm separately).
; The payload writes percentages at S_N and S_N + 8. Zero and 100 leave the view unchanged.
; No XML letterbox or preset reads. That data area may contain unrelated code.
; FOV' = 2*atan(tan(FOV/2) * pct/100), applied after the native camera settings.
; The payload clamps pct to 30..400. Inputs >= 160 degrees are left alone.
;
; Hooks = the ultrawide v0.3 ones (ultrawide\uw_fov.asm, LIVE PROVEN; the slider build of this cave LIVE PROVEN
; 2026-11-28): C1 0xA7A35B viewport FOV, C2 0xA7A44C previous-frame FOV (TAA / motion stays consistent),
; R1 0xA78625 render-slot camera frame FOV, P1 0x196C03C grcViewport::Perspective.
; Filter (Kemerd / VIctory-NVIDIA-RT, GPL-3, crates/victory-gpu/src/aspect.rs projection()): only a 16:9 +-2 %
; perspective is touched. C1/C2/R1 test the display aspect global 0xE7BBB18 (the camera function copied exactly
; this value to [rbp-0xee0] at 0xA7A32C); P1 tests its aspect argument (xmm1).
; No imports; the only call out is isfp (fov_fp.asm). Memory writes: own stack, render-slot FOV (R1, as v0.3).
; No buttons (the L3 + D-pad slider of v1 is removed: the game uses those buttons).
; Licence GPL-3.0 (filter and widen rule derived from VIctory-NVIDIA-RT).

bits 64
%ifndef CAVE
%define CAVE 0x8F6A270
%endif
org CAVE
%define RVA(x) ($$ + (x) - CAVE)

%define G_ASPECT     0xE7BBB18
%define G_DEBUGFLAGS 0xD826A14
%define ASP_LO       0x3FDF0123
%define ASP_RANGE    0x00091A2C
%define FOV_MAX      0x43200000
%define PI_360       0x3C0EFA35
%define STEP         0x3C23D70A
%define R360_PI      0x42E52EE1
%define S_N          0xE7C7F80
%define S_NFP        0xE7C7F88
%define ISFP         0x8F6BFA8      ; fov_fp.asm (second, small cave)

%define RET_C1  0xA7A363
%define RET_C2  0xA7A454
%define RET_R1  0xA7862C
%define RET_P1  0x196C044

; ---- C1: 0xA7A35B  (was vmovss xmm0, [rbp-0xe30])
c1:     call    cfov
        jmp     RVA(RET_C1)

; ---- C2: 0xA7A44C  (was vmovsd xmm0, [rbp-0xe30] = {FOV, near})
c2:     call    cfov
        vpinsrd xmm0, xmm0, [rbp-0xe2c], 1
        jmp     RVA(RET_C2)

; ---- R1: 0xA78625  (was test byte [0xD826A14], 4). rbx = 0xDCC8350, r12 = slot index.
r1:     push    rax
        push    rcx
        push    rdx
        imul    rdx, r12, 0xB0
        add     rdx, rbx
        mov     ecx, [rel RVA(G_ASPECT)]
        mov     eax, [rdx+0x1CC0+0x50]
        call    widen
        mov     [rdx+0x1CC0+0x50], eax
        pop     rdx
        pop     rcx
        pop     rax
        test    byte [rel RVA(G_DEBUGFLAGS)], 4     ; the original instruction (sets the flags)
        jmp     RVA(RET_R1)

; ---- P1: 0x196C03C  (was vmovss [rbx+0x6dc], xmm1) in grcViewport::Perspective(xmm0 fov, xmm1 aspect)
p1:     push    rax
        push    rcx
        vmovd   ecx, xmm1
        vmovd   eax, xmm0
        call    widen
        vmovd   xmm0, eax
        pop     rcx
        pop     rax
        vmovss  [rbx+0x6dc], xmm1
        jmp     RVA(RET_P1)

; ---- cfov: xmm0 := widen([rbp-0xe30]) (upper lanes zero, as the original vmovss). Keeps every GPR.
cfov:   push    rax
        push    rcx
        mov     ecx, [rel RVA(G_ASPECT)]
        mov     eax, [rbp-0xe30]
        call    widen
        vmovd   xmm0, eax
        pop     rcx
        pop     rax
        ret

; ---- widen: eax = FOV bits (degrees, vertical), ecx = aspect bits -> eax. Clobbers ecx and flags only.
widen:  sub     ecx, ASP_LO
        cmp     ecx, ASP_RANGE
        ja      .r                      ; not the 16:9 perspective
        cmp     eax, FOV_MAX
        jae     .r                      ; >= 160, negative, NaN
        push    rax
        lea     rax, [rel RVA(S_N)]
        call    RVA(ISFP)
        jne     .tp
        add     rax, 8                  ; first person: S_NFP
.tp:    mov     ecx, [rax]
        pop     rax
        test    ecx, ecx
        jz      .r
        sub     ecx, 100                ; n = pct - 100
        jz      .r                      ; neutral is bit-exact
.go:    sub     rsp, 8
        mov     [rsp+4], ecx            ; n
        mov     [rsp], eax
        fld     dword [rsp]
        mov     dword [rsp], PI_360     ; degrees -> half angle in radians
        fmul    dword [rsp]
        fptan                           ; st0 = 1, st1 = t
        fstp    st0
        fld     st0
        fimul   dword [rsp+4]
        mov     dword [rsp], STEP       ; 0.01
        fmul    dword [rsp]
        faddp   st1, st0                ; * (1 + n/100) = * pct/100
        fld1
        fpatan                          ; atan(t'), always < 90 deg
        mov     dword [rsp], R360_PI    ; half angle in radians -> full angle in degrees
        fmul    dword [rsp]
        fstp    dword [rsp]
        mov     eax, [rsp]
        add     rsp, 8
.r:     ret
