.intel_syntax noprefix
.code64


.macro VEC_NOERR n
    .align 8
    .global vector\n
vector\n:
    push 0
    push \n
    jmp isr_common
.endm

.macro VEC_ERR n
    .align 8
    .global vector\n
vector\n:
    push \n
    jmp isr_common
.endm

.macro VEC_ADDR n
    .quad vector\n
.endm

isr_common:
    push r15
    push r14
    push r13
    push r12
    push r11
    push r10
    push r9
    push r8
    push rbp
    push rdi
    push rsi
    push rdx
    push rcx
    push rbx
    push rax

    /* Frame placement depends on the ring the interrupt came from
     * (frame->cs & 3, at rsp+144):
     *
     *   ring 3: the CPU pushed a full 22-qword frame (SS/RSP included,
     *     because the privilege change switched stacks via TSS RSP0).
     *     Relocate it to [user RSP - 128 - 176], 16-byte aligned -- below
     *     the SysV red zone, which must survive -- and run the handler on
     *     the user stack, so a yield-from-IRQ saves its context on the
     *     interrupted thread's own stack.  The privilege-changing iretq
     *     loads RSP from the frame, so the epilogue's exact RSP does not
     *     matter here.
     *   ring 0: no relocation.  The CPU pushed only RIP/CS/RFLAGS (no
     *     privilege change; hardware IRQs no longer use IST -- see
     *     gdt_tss_init), so the frame is already on the interrupted stack
     *     at [RSP - 160] and the rsp/ss slots of int_frame_t are phantom
     *     copies of whatever sits at the top of that stack.  The pops and
     *     add 16 below then leave RSP pointing at the RIP slot, and the
     *     same-privilege iretq restores the interrupted RSP exactly.
     *
     * The old code relocated every delivery to [interrupted RSP - 304]
     * and routed IRQs 32-47 through IST1, assuming the CPU pushes SS/RSP
     * for IST delivery from ring 0.  It does not -- on real hardware
     * (KVM) that delivery also pushes only RIP/CS/RFLAGS, so the qword
     * read as frame->rsp was IST-stack trash and every ring0 IRQ frame
     * was copied to a fixed garbage address in BSS.  A yield-from-IRQ
     * saved its context there, the next IRQ's relocation overwrote it,
     * and the resumed thread popped garbage: boot wedged under
     * -accel kvm shortly after the ext2 writes of the ncvm probe, while
     * QEMU's TCG (which pushes a full frame) booted fine. */
    test byte ptr [rsp + 144], 3
    jz .Ldispatch                      /* ring0: frame is on the right stack */
    mov rbx, [rsp + 160]               /* interrupted user RSP (frame->rsp) */
    lea rdi, [rbx - 304]               /* 128 (red zone) + 176 (frame) */
    and rdi, -16
    mov rsi, rsp
    mov rcx, 22
    cld
    rep movsq
    lea rsp, [rdi - 176]               /* rdi advanced by 176; point at frame */
.Ldispatch:
    mov rdi, rsp
    call isr_dispatch_c

    pop rax
    pop rbx
    pop rcx
    pop rdx
    pop rsi
    pop rdi
    pop rbp
    pop r8
    pop r9
    pop r10
    pop r11
    pop r12
    pop r13
    pop r14
    pop r15

    add rsp, 16
    iretq

VEC_NOERR 0
VEC_NOERR 1
VEC_NOERR 2
VEC_NOERR 3
VEC_NOERR 4
VEC_NOERR 5
VEC_NOERR 6
VEC_NOERR 7
VEC_ERR 8
VEC_NOERR 9
VEC_ERR 10
VEC_ERR 11
VEC_ERR 12
VEC_ERR 13
VEC_ERR 14
VEC_NOERR 15
VEC_NOERR 16
VEC_ERR 17
VEC_NOERR 18
VEC_NOERR 19
VEC_NOERR 20
VEC_ERR 21
VEC_NOERR 22
VEC_NOERR 23
VEC_NOERR 24
VEC_NOERR 25
VEC_NOERR 26
VEC_NOERR 27
VEC_NOERR 28
VEC_NOERR 29
VEC_NOERR 30
VEC_NOERR 31

VEC_NOERR 32
VEC_NOERR 33
VEC_NOERR 34
VEC_NOERR 35
VEC_NOERR 36
VEC_NOERR 37
VEC_NOERR 38
VEC_NOERR 39
VEC_NOERR 40
VEC_NOERR 41
VEC_NOERR 42
VEC_NOERR 43
VEC_NOERR 44
VEC_NOERR 45
VEC_NOERR 46
VEC_NOERR 47
VEC_NOERR 48
VEC_NOERR 49
VEC_NOERR 50
VEC_NOERR 51
VEC_NOERR 52
VEC_NOERR 53
VEC_NOERR 54
VEC_NOERR 55
VEC_NOERR 56
VEC_NOERR 57
VEC_NOERR 58
VEC_NOERR 59
VEC_NOERR 60
VEC_NOERR 61
VEC_NOERR 62
VEC_NOERR 63
VEC_NOERR 64
VEC_NOERR 65
VEC_NOERR 66
VEC_NOERR 67
VEC_NOERR 68
VEC_NOERR 69
VEC_NOERR 70
VEC_NOERR 71
VEC_NOERR 72
VEC_NOERR 73
VEC_NOERR 74
VEC_NOERR 75
VEC_NOERR 76
VEC_NOERR 77
VEC_NOERR 78
VEC_NOERR 79
VEC_NOERR 80
VEC_NOERR 81
VEC_NOERR 82
VEC_NOERR 83
VEC_NOERR 84
VEC_NOERR 85
VEC_NOERR 86
VEC_NOERR 87
VEC_NOERR 88
VEC_NOERR 89
VEC_NOERR 90
VEC_NOERR 91
VEC_NOERR 92
VEC_NOERR 93
VEC_NOERR 94
VEC_NOERR 95
VEC_NOERR 96
VEC_NOERR 97
VEC_NOERR 98
VEC_NOERR 99
VEC_NOERR 100
VEC_NOERR 101
VEC_NOERR 102
VEC_NOERR 103
VEC_NOERR 104
VEC_NOERR 105
VEC_NOERR 106
VEC_NOERR 107
VEC_NOERR 108
VEC_NOERR 109
VEC_NOERR 110
VEC_NOERR 111
VEC_NOERR 112
VEC_NOERR 113
VEC_NOERR 114
VEC_NOERR 115
VEC_NOERR 116
VEC_NOERR 117
VEC_NOERR 118
VEC_NOERR 119
VEC_NOERR 120
VEC_NOERR 121
VEC_NOERR 122
VEC_NOERR 123
VEC_NOERR 124
VEC_NOERR 125
VEC_NOERR 126
VEC_NOERR 127
VEC_NOERR 128
VEC_NOERR 129
VEC_NOERR 130
VEC_NOERR 131
VEC_NOERR 132
VEC_NOERR 133
VEC_NOERR 134
VEC_NOERR 135
VEC_NOERR 136
VEC_NOERR 137
VEC_NOERR 138
VEC_NOERR 139
VEC_NOERR 140
VEC_NOERR 141
VEC_NOERR 142
VEC_NOERR 143
VEC_NOERR 144
VEC_NOERR 145
VEC_NOERR 146
VEC_NOERR 147
VEC_NOERR 148
VEC_NOERR 149
VEC_NOERR 150
VEC_NOERR 151
VEC_NOERR 152
VEC_NOERR 153
VEC_NOERR 154
VEC_NOERR 155
VEC_NOERR 156
VEC_NOERR 157
VEC_NOERR 158
VEC_NOERR 159
VEC_NOERR 160
VEC_NOERR 161
VEC_NOERR 162
VEC_NOERR 163
VEC_NOERR 164
VEC_NOERR 165
VEC_NOERR 166
VEC_NOERR 167
VEC_NOERR 168
VEC_NOERR 169
VEC_NOERR 170
VEC_NOERR 171
VEC_NOERR 172
VEC_NOERR 173
VEC_NOERR 174
VEC_NOERR 175
VEC_NOERR 176
VEC_NOERR 177
VEC_NOERR 178
VEC_NOERR 179
VEC_NOERR 180
VEC_NOERR 181
VEC_NOERR 182
VEC_NOERR 183
VEC_NOERR 184
VEC_NOERR 185
VEC_NOERR 186
VEC_NOERR 187
VEC_NOERR 188
VEC_NOERR 189
VEC_NOERR 190
VEC_NOERR 191
VEC_NOERR 192
VEC_NOERR 193
VEC_NOERR 194
VEC_NOERR 195
VEC_NOERR 196
VEC_NOERR 197
VEC_NOERR 198
VEC_NOERR 199
VEC_NOERR 200
VEC_NOERR 201
VEC_NOERR 202
VEC_NOERR 203
VEC_NOERR 204
VEC_NOERR 205
VEC_NOERR 206
VEC_NOERR 207
VEC_NOERR 208
VEC_NOERR 209
VEC_NOERR 210
VEC_NOERR 211
VEC_NOERR 212
VEC_NOERR 213
VEC_NOERR 214
VEC_NOERR 215
VEC_NOERR 216
VEC_NOERR 217
VEC_NOERR 218
VEC_NOERR 219
VEC_NOERR 220
VEC_NOERR 221
VEC_NOERR 222
VEC_NOERR 223
VEC_NOERR 224
VEC_NOERR 225
VEC_NOERR 226
VEC_NOERR 227
VEC_NOERR 228
VEC_NOERR 229
VEC_NOERR 230
VEC_NOERR 231
VEC_NOERR 232
VEC_NOERR 233
VEC_NOERR 234
VEC_NOERR 235
VEC_NOERR 236
VEC_NOERR 237
VEC_NOERR 238
VEC_NOERR 239
VEC_NOERR 240
VEC_NOERR 241
VEC_NOERR 242
VEC_NOERR 243
VEC_NOERR 244
VEC_NOERR 245
VEC_NOERR 246
VEC_NOERR 247
VEC_NOERR 248
VEC_NOERR 249
VEC_NOERR 250
VEC_NOERR 251
VEC_NOERR 252
VEC_NOERR 253
VEC_NOERR 254
VEC_NOERR 255

.section .rodata
.global vector_table
vector_table:
    VEC_ADDR 0
    VEC_ADDR 1
    VEC_ADDR 2
    VEC_ADDR 3
    VEC_ADDR 4
    VEC_ADDR 5
    VEC_ADDR 6
    VEC_ADDR 7
    VEC_ADDR 8
    VEC_ADDR 9
    VEC_ADDR 10
    VEC_ADDR 11
    VEC_ADDR 12
    VEC_ADDR 13
    VEC_ADDR 14
    VEC_ADDR 15
    VEC_ADDR 16
    VEC_ADDR 17
    VEC_ADDR 18
    VEC_ADDR 19
    VEC_ADDR 20
    VEC_ADDR 21
    VEC_ADDR 22
    VEC_ADDR 23
    VEC_ADDR 24
    VEC_ADDR 25
    VEC_ADDR 26
    VEC_ADDR 27
    VEC_ADDR 28
    VEC_ADDR 29
    VEC_ADDR 30
    VEC_ADDR 31
    VEC_ADDR 32
    VEC_ADDR 33
    VEC_ADDR 34
    VEC_ADDR 35
    VEC_ADDR 36
    VEC_ADDR 37
    VEC_ADDR 38
    VEC_ADDR 39
    VEC_ADDR 40
    VEC_ADDR 41
    VEC_ADDR 42
    VEC_ADDR 43
    VEC_ADDR 44
    VEC_ADDR 45
    VEC_ADDR 46
    VEC_ADDR 47
    VEC_ADDR 48
    VEC_ADDR 49
    VEC_ADDR 50
    VEC_ADDR 51
    VEC_ADDR 52
    VEC_ADDR 53
    VEC_ADDR 54
    VEC_ADDR 55
    VEC_ADDR 56
    VEC_ADDR 57
    VEC_ADDR 58
    VEC_ADDR 59
    VEC_ADDR 60
    VEC_ADDR 61
    VEC_ADDR 62
    VEC_ADDR 63
    VEC_ADDR 64
    VEC_ADDR 65
    VEC_ADDR 66
    VEC_ADDR 67
    VEC_ADDR 68
    VEC_ADDR 69
    VEC_ADDR 70
    VEC_ADDR 71
    VEC_ADDR 72
    VEC_ADDR 73
    VEC_ADDR 74
    VEC_ADDR 75
    VEC_ADDR 76
    VEC_ADDR 77
    VEC_ADDR 78
    VEC_ADDR 79
    VEC_ADDR 80
    VEC_ADDR 81
    VEC_ADDR 82
    VEC_ADDR 83
    VEC_ADDR 84
    VEC_ADDR 85
    VEC_ADDR 86
    VEC_ADDR 87
    VEC_ADDR 88
    VEC_ADDR 89
    VEC_ADDR 90
    VEC_ADDR 91
    VEC_ADDR 92
    VEC_ADDR 93
    VEC_ADDR 94
    VEC_ADDR 95
    VEC_ADDR 96
    VEC_ADDR 97
    VEC_ADDR 98
    VEC_ADDR 99
    VEC_ADDR 100
    VEC_ADDR 101
    VEC_ADDR 102
    VEC_ADDR 103
    VEC_ADDR 104
    VEC_ADDR 105
    VEC_ADDR 106
    VEC_ADDR 107
    VEC_ADDR 108
    VEC_ADDR 109
    VEC_ADDR 110
    VEC_ADDR 111
    VEC_ADDR 112
    VEC_ADDR 113
    VEC_ADDR 114
    VEC_ADDR 115
    VEC_ADDR 116
    VEC_ADDR 117
    VEC_ADDR 118
    VEC_ADDR 119
    VEC_ADDR 120
    VEC_ADDR 121
    VEC_ADDR 122
    VEC_ADDR 123
    VEC_ADDR 124
    VEC_ADDR 125
    VEC_ADDR 126
    VEC_ADDR 127
    VEC_ADDR 128
    VEC_ADDR 129
    VEC_ADDR 130
    VEC_ADDR 131
    VEC_ADDR 132
    VEC_ADDR 133
    VEC_ADDR 134
    VEC_ADDR 135
    VEC_ADDR 136
    VEC_ADDR 137
    VEC_ADDR 138
    VEC_ADDR 139
    VEC_ADDR 140
    VEC_ADDR 141
    VEC_ADDR 142
    VEC_ADDR 143
    VEC_ADDR 144
    VEC_ADDR 145
    VEC_ADDR 146
    VEC_ADDR 147
    VEC_ADDR 148
    VEC_ADDR 149
    VEC_ADDR 150
    VEC_ADDR 151
    VEC_ADDR 152
    VEC_ADDR 153
    VEC_ADDR 154
    VEC_ADDR 155
    VEC_ADDR 156
    VEC_ADDR 157
    VEC_ADDR 158
    VEC_ADDR 159
    VEC_ADDR 160
    VEC_ADDR 161
    VEC_ADDR 162
    VEC_ADDR 163
    VEC_ADDR 164
    VEC_ADDR 165
    VEC_ADDR 166
    VEC_ADDR 167
    VEC_ADDR 168
    VEC_ADDR 169
    VEC_ADDR 170
    VEC_ADDR 171
    VEC_ADDR 172
    VEC_ADDR 173
    VEC_ADDR 174
    VEC_ADDR 175
    VEC_ADDR 176
    VEC_ADDR 177
    VEC_ADDR 178
    VEC_ADDR 179
    VEC_ADDR 180
    VEC_ADDR 181
    VEC_ADDR 182
    VEC_ADDR 183
    VEC_ADDR 184
    VEC_ADDR 185
    VEC_ADDR 186
    VEC_ADDR 187
    VEC_ADDR 188
    VEC_ADDR 189
    VEC_ADDR 190
    VEC_ADDR 191
    VEC_ADDR 192
    VEC_ADDR 193
    VEC_ADDR 194
    VEC_ADDR 195
    VEC_ADDR 196
    VEC_ADDR 197
    VEC_ADDR 198
    VEC_ADDR 199
    VEC_ADDR 200
    VEC_ADDR 201
    VEC_ADDR 202
    VEC_ADDR 203
    VEC_ADDR 204
    VEC_ADDR 205
    VEC_ADDR 206
    VEC_ADDR 207
    VEC_ADDR 208
    VEC_ADDR 209
    VEC_ADDR 210
    VEC_ADDR 211
    VEC_ADDR 212
    VEC_ADDR 213
    VEC_ADDR 214
    VEC_ADDR 215
    VEC_ADDR 216
    VEC_ADDR 217
    VEC_ADDR 218
    VEC_ADDR 219
    VEC_ADDR 220
    VEC_ADDR 221
    VEC_ADDR 222
    VEC_ADDR 223
    VEC_ADDR 224
    VEC_ADDR 225
    VEC_ADDR 226
    VEC_ADDR 227
    VEC_ADDR 228
    VEC_ADDR 229
    VEC_ADDR 230
    VEC_ADDR 231
    VEC_ADDR 232
    VEC_ADDR 233
    VEC_ADDR 234
    VEC_ADDR 235
    VEC_ADDR 236
    VEC_ADDR 237
    VEC_ADDR 238
    VEC_ADDR 239
    VEC_ADDR 240
    VEC_ADDR 241
    VEC_ADDR 242
    VEC_ADDR 243
    VEC_ADDR 244
    VEC_ADDR 245
    VEC_ADDR 246
    VEC_ADDR 247
    VEC_ADDR 248
    VEC_ADDR 249
    VEC_ADDR 250
    VEC_ADDR 251
    VEC_ADDR 252
    VEC_ADDR 253
    VEC_ADDR 254
    VEC_ADDR 255
