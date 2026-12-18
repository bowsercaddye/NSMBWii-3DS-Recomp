	.text
	.globl k
k:
	li r4, 3
	mtctr r12
	li r9, 3
	mtctr r9
1:
	add. r5, r4, r31
	bdnz 1b
	fabs. f1, f0
	subf. r8, r3, r6
	subf r31, r7, r4
	mcrf cr1, cr0
	cmpwi cr7, r12, 14839
	add r11, r11, r6
	rlwinm r6, r5, 23, 0, 16
	or. r12, r30, r8
	blr
k_end:
f_callee:
	blr
