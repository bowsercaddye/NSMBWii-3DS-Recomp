	.text
	.globl k
k:
	addi r5, r7, -5373
	stw r10, -4(r30)
	cmpwi cr0, r4, 24485
	slwi r9, r12, 13
	cror 11, 6, 4
	crandc 24, 28, 20
	mfcr r31
	stfs f5, -8(r5)
	cmpwi cr0, r31, 32390
	li r12, 1
	mtctr r11
	li r9, 3
	mtctr r9
1:
	add. r3, r31, r4
	lwz r5, 0(r5)
	lwz r8, 0(r10)
	bdnz 1b
	srawi r11, r6, 6
	rlwinm r7, r30, 30, 4, 10
	srwi r7, r10, 5
	fcmpo cr1, f0, f2
	stb r31, -4(r7)
	ori r8, r9, 6646
	stb r9, -4(r11)
	add. r11, r3, r5
	lfs f1, 0(r5)
	li r6, 1
	mtctr r31
	li r9, 3
	mtctr r9
2:
	lwz r6, 0(r5)
	cmpw cr6, r9, r7
	lwz r12, 0(r30)
	bdnz 2b
	li r4, 3
	mtctr r4
	li r9, 3
	mtctr r9
3:
	add. r12, r4, r11
	add. r6, r12, r5
	bdnz 3b
	cmpwi cr2, r31, 19832
	stb r6, 16(r6)
	ori r4, r5, 64612
	cntlzw. r7, r11
	blr
k_end:
f_callee:
	blr
