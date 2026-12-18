	.text
	.globl k
k:
	andi. r11, r30, 5684
	bl f_callee
	creqv 6, 20, 16
	mcrxr cr6
	mcrxr cr0
	mcrxr cr6
	sth r8, 4(r10)
	mcrxr cr0
	mcrf cr7, cr2
	li r7, 1
	mtctr r12
	li r9, 3
	mtctr r9
1:
	add. r30, r12, r9
	add. r7, r10, r7
	bdnz 1b
	cntlzw. r8, r7
	mcrxr cr7
	ori r31, r12, 52104
	xori r5, r11, 22257
	blr
k_end:
f_callee:
	blr
