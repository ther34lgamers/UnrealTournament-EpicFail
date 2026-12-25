# appGetDllHandle for OldUnreal's statically linked macOS engines (tools/mac_engine_patch.py), x86-64.
# rdi = const wchar_t* path without extension (UTF-32). Returns dlopen(utf8(path) + ".dylib", RTLD_LAZY|RTLD_GLOBAL|RTLD_NODELETE),
# or (void*)-1 as the stock stub always did.
	.text
	.globl _uem_getdll
	.p2align 4
_uem_getdll:
	pushq	%rbp
	movq	%rsp, %rbp
	subq	$4096, %rsp
	movq	%rsp, %rsi
	leaq	4080(%rsp), %r8
Lloop:
	cmpq	%r8, %rsi
	jae	Lfail
	movl	(%rdi), %eax
	addq	$4, %rdi
	testl	%eax, %eax
	jz	Ldone
	cmpl	$0x80, %eax
	jb	Lone
	cmpl	$0x800, %eax
	jb	Ltwo
	cmpl	$0x10000, %eax
	jb	Lthree
	movl	%eax, %ecx
	shrl	$18, %ecx
	orl	$0xf0, %ecx
	movb	%cl, (%rsi)
	incq	%rsi
	movl	%eax, %ecx
	shrl	$12, %ecx
	andl	$0x3f, %ecx
	orl	$0x80, %ecx
	movb	%cl, (%rsi)
	incq	%rsi
	jmp	Lcont
Lthree:
	movl	%eax, %ecx
	shrl	$12, %ecx
	orl	$0xe0, %ecx
	movb	%cl, (%rsi)
	incq	%rsi
Lcont:
	movl	%eax, %ecx
	shrl	$6, %ecx
	andl	$0x3f, %ecx
	orl	$0x80, %ecx
	movb	%cl, (%rsi)
	incq	%rsi
	jmp	Llast
Ltwo:
	movl	%eax, %ecx
	shrl	$6, %ecx
	orl	$0xc0, %ecx
	movb	%cl, (%rsi)
	incq	%rsi
Llast:
	andl	$0x3f, %eax
	orl	$0x80, %eax
Lone:
	movb	%al, (%rsi)
	incq	%rsi
	jmp	Lloop
Ldone:
	movl	$0x6c79642e, (%rsi)
	movl	$0x00006269, 4(%rsi)
	movq	%rsp, %rdi
	movl	$0x89, %esi
	callq	_dlopen
	testq	%rax, %rax
	jnz	Lout
Lfail:
	movq	$-1, %rax
Lout:
	leave
	retq
