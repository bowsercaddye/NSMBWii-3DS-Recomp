	.text
	.globl k
k:
	li r9, 1
	mtctr r4
	li r9, 3
	mtctr r9
1:
	stw r9, 4(r8)
	bdnz 1b
	cmplwi cr7, r31, 21809
	mcrf cr0, cr1
	stb r11, -8(r6)
	cmplw cr1, r31, r9
	add. r30, r9, r5
	lfs f4, -8(r10)
	cmpw cr2, r8, r3
	mcrf cr6, cr1
	cmpw cr0, r10, r4
	fcmpo cr0, f3, f2
	lha r5, -16(r10)
	fcmpu cr2, f0, f0
	xori r7, r6, 9731
	extsh. r10, r10
	rlwinm r10, r12, 2, 16, 19
	bge cr7, 2f
	fsubs. f2, f5, f1
	xori r3, r12, 16459
	and. r6, r4, r7
2:
	bl f_callee
	crandc 26, 24, 1
	rlwinm. r3, r11, 22, 27, 31
	subf. r30, r30, r10
	bl f_callee
	xori r31, r5, 62112
	xori r3, r4, 64156
	bl f_callee
	blr
k_end:
f_callee:
	blr
