	.text
	.globl k
k:
	xor. r5, r6, r8
	li r11, 1
	mtctr r4
	li r9, 3
	mtctr r9
1:
	cmpw cr2, r4, r3
	cmpw cr0, r12, r31
	bdnz 1b
	fcmpu cr0, f1, f4
	subf. r4, r10, r11
	rlwinm. r3, r10, 25, 11, 24
	bne cr1, 2f
	extsh. r5, r30
	lwz r4, 12(r10)
2:
	or r3, r4, r9
	fcmpo cr7, f6, f1
	fsubs. f3, f6, f2
	lha r10, 0(r11)
	add. r6, r10, r5
	fcmpu cr7, f4, f5
	rlwinm. r6, r8, 2, 24, 29
	rlwinm r11, r11, 11, 9, 27
	mcrf cr0, cr2
	mfcr r10
	add r6, r7, r3
	blr
k_end:
f_callee:
	blr
