	.text
	.globl k
k:
	fcmpu cr6, f1, f6
	mcrf cr6, cr0
	stw r10, 0(r7)
	mfcr r3
	creqv 29, 9, 16
	ori r5, r7, 43066
	stb r12, 0(r12)
	mcrf cr7, cr1
	mcrf cr6, cr0
	xor r9, r30, r3
	rlwinm. r30, r6, 29, 17, 29
	cmplw cr7, r10, r5
	mcrxr cr2
	stw r9, 0(r3)
	li r11, 3
	mtctr r4
	li r9, 3
	mtctr r9
1:
	stw r4, 4(r4)
	bdnz 1b
	mcrf cr0, cr1
	cmpw cr2, r30, r31
	bl f_callee
	rlwinm r30, r30, 0, 0, 20
	beq cr2, 2f
	stfs f5, -4(r31)
	srwi r11, r30, 4
	li r9, 1
	mtctr r3
	li r9, 3
	mtctr r9
3:
	cmpw cr1, r12, r3
	bdnz 3b
	cmplwi cr0, r3, 2859
	beq cr2, 4f
	crorc 7, 13, 19
	sth r30, 8(r7)
	li r31, 3
	mtctr r9
	li r9, 3
	mtctr r9
5:
	add. r10, r7, r30
	cmpw cr7, r8, r9
	lwz r3, 0(r5)
	bdnz 5b
	bgt cr0, 6f
	lbz r3, -16(r4)
4:
	crandc 25, 5, 15
2:
6:
	cmplwi cr6, r9, 580
	blr
k_end:
f_callee:
	blr
