	.text
	.globl k
k:
	lhz r5, 16(r10)
	extsh r12, r10
	crorc 28, 24, 3
	bge cr2, 1f
	cmplw cr6, r5, r30
	add. r6, r10, r9
	bl f_callee
	add r10, r12, r7
	li r3, 2
	mtctr r3
	li r9, 3
	mtctr r9
2:
	cmpw cr7, r12, r4
	cmpw cr0, r5, r3
	stw r3, 4(r6)
	bdnz 2b
	crnor 22, 15, 1
	or r12, r3, r3
	rlwinm r5, r31, 20, 1, 29
	li r4, 3
	mtctr r4
	li r9, 3
	mtctr r9
3:
	stw r6, 4(r31)
	cmpw cr1, r8, r11
	stw r3, 4(r31)
	bdnz 3b
	beq cr0, 4f
	bne cr6, 5f
1:
	bgt cr2, 6f
	fcmpo cr6, f0, f6
	lbz r12, -4(r12)
	srawi r7, r30, 22
	lfs f7, 8(r12)
	bgt cr0, 7f
	fcmpu cr1, f5, f0
	li r4, 2
	mtctr r8
	li r9, 3
	mtctr r9
8:
	lwz r5, 0(r12)
	stw r8, 4(r9)
	stw r9, 4(r7)
	bdnz 8b
6:
	crandc 6, 27, 4
	sth r6, -8(r11)
	addi r4, r3, 26859
4:
	rlwinm. r10, r8, 25, 2, 25
	add r31, r8, r30
	cmpwi cr7, r9, 23904
5:
	extsh r9, r9
	fadds. f0, f0, f0
	cmpw cr0, r9, r7
	fcmpu cr6, f7, f6
	ori r30, r8, 6999
7:
	mcrf cr0, cr2
	fneg. f0, f2
	bl f_callee
	lhz r10, -8(r3)
	blr
k_end:
f_callee:
	blr
