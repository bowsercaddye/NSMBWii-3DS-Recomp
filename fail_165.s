	.text
	.globl k
k:
	lfs f0, -8(r12)
	fsubs. f2, f0, f0
	sth r11, 8(r10)
	cmplw cr6, r7, r4
	subf r4, r31, r3
	bl f_callee
	rlwinm r12, r4, 30, 13, 15
	li r30, 1
	mtctr r6
	li r9, 3
	mtctr r9
1:
	cmpw cr2, r8, r3
	bdnz 1b
	mcrxr cr7
	rlwinm. r9, r6, 24, 0, 30
	ori r12, r3, 52488
	lfs f1, 0(r10)
	mcrxr cr7
	rlwinm r5, r5, 29, 16, 21
	slwi r12, r8, 8
	subf r5, r30, r8
	or. r8, r7, r30
	rlwinm r11, r6, 24, 2, 13
	stfs f2, -4(r11)
	mcrf cr1, cr7
	mtcrf 122, r10
	xori r3, r4, 35788
	blr
k_end:
f_callee:
	blr
