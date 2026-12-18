	.text
	.globl k
k:
	addi r9, r31, -28975
	stfs f1, 0(r10)
	cmpwi cr1, r7, 17885
	subf r3, r12, r8
	fcmpu cr1, f2, f2
	rlwinm. r12, r30, 5, 4, 16
	extsh. r8, r11
	fcmpo cr6, f4, f7
	lhz r7, -4(r8)
	stfs f4, 0(r11)
	neg. r3, r5
	subf. r6, r8, r8
	sth r7, 12(r8)
	mcrf cr0, cr2
	add r7, r7, r12
	mcrxr cr2
	fsubs. f0, f2, f6
	xori r4, r31, 25871
	cmplw cr6, r4, r4
	extsh. r7, r8
	fabs. f6, f6
	mcrf cr1, cr2
	rlwinm r12, r11, 3, 9, 9
	cmpwi cr6, r30, 2545
	fabs. f2, f4
	li r31, 1
	mtctr r11
	li r9, 3
	mtctr r9
1:
	add. r7, r31, r31
	add. r6, r12, r6
	bdnz 1b
	or. r10, r31, r30
	cmplw cr1, r6, r9
	lfs f5, 8(r6)
	cmplwi cr7, r7, 17340
	lfs f3, 8(r3)
	andi. r8, r8, 24677
	cmpwi cr0, r31, 10356
	rlwinm r6, r11, 13, 14, 29
	lfs f6, 4(r7)
	blr
k_end:
f_callee:
	blr
