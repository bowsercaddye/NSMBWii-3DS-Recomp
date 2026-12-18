	.text
	.globl k
k:
	li r7, 2
	mtctr r7
	li r9, 3
	mtctr r9
1:
	stw r3, 4(r30)
	cmpw cr0, r9, r9
	lwz r3, 0(r5)
	bdnz 1b
	bgt cr2, 2f
	mtcrf 199, r31
	addi r11, r12, -24201
	rlwinm r5, r9, 17, 6, 21
	rlwinm. r31, r5, 4, 17, 26
	addi r12, r4, -24829
	cmpwi cr2, r12, 4593
2:
	stb r10, -4(r5)
	stfs f3, -4(r5)
	extsb r31, r11
	lbz r6, -4(r5)
	lha r31, -8(r7)
	cmpwi cr7, r4, 28327
	add. r30, r6, r31
	crnand 16, 24, 25
	ori r8, r31, 19131
	lfs f4, 0(r5)
	srawi r5, r8, 28
	rlwinm. r7, r31, 21, 13, 31
	fcmpo cr2, f6, f0
	mcrf cr1, cr6
	lfs f2, 8(r7)
	sth r12, -4(r6)
	subf r4, r9, r6
	lha r5, -12(r7)
	subf r31, r7, r10
	srwi r7, r7, 16
	bl f_callee
	add. r12, r12, r3
	blr
k_end:
f_callee:
	blr
