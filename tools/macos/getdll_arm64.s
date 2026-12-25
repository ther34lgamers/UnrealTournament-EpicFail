// appGetDllHandle for OldUnreal's statically linked macOS engines (tools/mac_engine_patch.py).
// x0 = const wchar_t* path without extension (UTF-32). Returns dlopen(utf8(path) + ".dylib", RTLD_LAZY|RTLD_GLOBAL|RTLD_NODELETE),
// or (void*)-1 as the stock stub always did, so packages without a module behave as before.
	.text
	.globl _uem_getdll
	.p2align 2
_uem_getdll:
	stp	x29, x30, [sp, #-16]!
	mov	x29, sp
	sub	sp, sp, #4096
	mov	x1, sp
	add	x4, sp, #4080
Lloop:
	cmp	x1, x4
	b.hs	Lfail
	ldr	w2, [x0], #4
	cbz	w2, Ldone
	cmp	w2, #0x80
	b.lo	Lone
	cmp	w2, #0x800
	b.lo	Ltwo
	mov	w3, #0x10000
	cmp	w2, w3
	b.lo	Lthree
	lsr	w3, w2, #18
	orr	w3, w3, #0xf0
	strb	w3, [x1], #1
	ubfx	w3, w2, #12, #6
	orr	w3, w3, #0x80
	strb	w3, [x1], #1
	b	Lcont
Lthree:
	lsr	w3, w2, #12
	orr	w3, w3, #0xe0
	strb	w3, [x1], #1
Lcont:
	ubfx	w3, w2, #6, #6
	orr	w3, w3, #0x80
	strb	w3, [x1], #1
	b	Llast
Ltwo:
	lsr	w3, w2, #6
	orr	w3, w3, #0xc0
	strb	w3, [x1], #1
Llast:
	and	w2, w2, #0x3f
	orr	w2, w2, #0x80
Lone:
	strb	w2, [x1], #1
	b	Lloop
Ldone:
	mov	w2, #0x642e
	movk	w2, #0x6c79, lsl #16
	str	w2, [x1]
	mov	w2, #0x6269
	str	w2, [x1, #4]
	mov	x0, sp
	mov	w1, #0x89
	bl	_dlopen
	cbnz	x0, Lout
Lfail:
	mov	x0, #-1
Lout:
	mov	sp, x29
	ldp	x29, x30, [sp], #16
	ret
