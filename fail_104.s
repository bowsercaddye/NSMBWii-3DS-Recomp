	.text
	.globl k
k:
	crnor 5, 27, 22
	crnand 8, 5, 13
	subf. r10, r9, r30
	fcmpu cr7, f7, f6
	li r8, 2
	mtctr r8
	li r9, 3
	mtctr r9
1:
	lwz r11, 0(r6)
	stw r31, 4(r11)
	cmpw cr2, r11, r5
	bdnz 1b
	lbz r11, -8(r9)
	bl f_callee
	addi r10, r6, -27675
	addi r7, r10, 21240
	add r11, r8, r3
	mfcr r3
	sth r6, -8(r4)
	sth r5, 0(r31)
	fcmpu cr1, f1, f7
	cmpwi cr0, r6, 24111
	lbz r7, 8(r8)
	srawi r9, r11, 26
	lha r8, 0(r11)
	cmplw cr7, r10, r6
	rlwinm. r30, r31, 18, 19, 27
	fneg. f2, f5
	lfs f3, 4(r10)
	fcmpu cr7, f6, f0
	cmplwi cr7, r4, 20247
	stfs f7, -8(r6)
	or. r3, r8, r31
	bl f_callee
	beq cr7, 2f
	stb r7, 0(r3)
	srwi r3, r10, 8
	li r11, 2
	mtctr r10
	li r9, 3
	mtctr r9
3:
	add. r30, r12, r9
	bdnz 3b
	rlwinm r31, r3, 5, 8, 30
	li r10, 2
	mtctr r6
	li r9, 3
	mtctr r9
4:
	cmpw cr7, r11, r31
	lwz r9, 0(r11)
	cmpw cr2, r11, r5
	bdnz 4b
	rlwinm r3, r3, 20, 13, 16
	li r10, 3
	mtctr r10
	li r9, 3
	mtctr r9
5:
	cmpw cr2, r6, r4
	cmpw cr6, r30, r6
	bdnz 5b
	cmpwi cr2, r4, 28068
	bge cr7, 6f
2:
6:
	slwi r8, r3, 8
	bl f_callee
	blr
k_end:
f_callee:
	blr
