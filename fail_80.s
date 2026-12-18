	.text
	.globl k
k:
	addi r9, r30, 16071
	bge cr2, 1f
	mcrf cr7, cr1
	crxor 26, 12, 5
	crnor 12, 21, 16
	fmr. f7, f1
	addi r11, r11, -29417
1:
	fsubs. f7, f2, f2
	lhz r12, -8(r31)
	mfcr r31
	blr
k_end:
f_callee:
	blr
