	.text
	.globl k
k:
	fadds. f2, f5, f2
	lfs f6, 8(r12)
	srawi r10, r6, 8
	bl f_callee
	lbz r4, -4(r31)
	srwi r8, r10, 7
	cror 0, 18, 15
	li r9, 3
	mtctr r9
	li r9, 3
	mtctr r9
1:
	lwz r3, 0(r3)
	lwz r4, 0(r12)
	stw r4, 4(r10)
	bdnz 1b
	creqv 26, 20, 8
	srawi r4, r9, 25
	rlwinm. r5, r11, 15, 3, 21
	fcmpu cr6, f4, f7
	mcrxr cr2
	andi. r31, r12, 2242
	mtcrf 26, r12
	lfs f6, -8(r3)
	lfs f2, -8(r30)
	stfs f4, 8(r31)
	lfs f6, 8(r11)
	andi. r5, r11, 54794
	blr
k_end:
f_callee:
	blr
