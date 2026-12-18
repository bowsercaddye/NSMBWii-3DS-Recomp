	.text
	.globl k
k:
	rlwinm r31, r5, 26, 2, 7
	crandc 13, 21, 10
	li r7, 1
	mtctr r12
	li r9, 3
	mtctr r9
1:
	stw r11, 4(r3)
	stw r5, 4(r11)
	bdnz 1b
	stfs f3, 8(r6)
	cmplw cr2, r11, r30
	add r30, r12, r30
	crnand 6, 3, 25
	cmpw cr6, r8, r10
	lbz r9, -16(r8)
	stfs f3, -4(r3)
	fcmpu cr1, f0, f0
	blt cr6, 2f
	add r5, r4, r9
	stb r7, -12(r3)
	bl f_callee
	extsb. r11, r5
	subf r4, r5, r5
	mcrxr cr7
	addi r11, r31, -23238
	li r12, 2
	mtctr r31
	li r9, 3
	mtctr r9
3:
	lwz r5, 0(r8)
	bdnz 3b
	add r5, r7, r8
	stfs f0, 4(r11)
	fcmpu cr0, f5, f7
	cmplw cr2, r31, r11
	bne cr2, 4f
	add r31, r8, r4
	fcmpu cr6, f1, f2
	bgt cr7, 5f
5:
	mtcrf 21, r9
4:
	srawi r30, r8, 4
	li r7, 1
	mtctr r7
	li r9, 3
	mtctr r9
6:
	stw r31, 4(r11)
	add. r30, r12, r3
	bdnz 6b
2:
	stfs f5, 4(r30)
	slwi r4, r3, 15
	lha r5, -12(r6)
	mcrxr cr1
	blr
k_end:
f_callee:
	blr
