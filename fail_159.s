	.text
	.globl k
k:
	xori r4, r7, 7436
	li r30, 1
	mtctr r7
	li r9, 3
	mtctr r9
1:
	lwz r12, 0(r4)
	bdnz 1b
	mcrxr cr0
	li r5, 2
	mtctr r30
	li r9, 3
	mtctr r9
2:
	add. r6, r5, r3
	cmpw cr0, r8, r7
	stw r12, 4(r7)
	bdnz 2b
	mcrxr cr2
	beq cr2, 3f
	stw r3, 12(r7)
	fcmpu cr6, f0, f4
	addi r7, r7, -31894
	mcrf cr1, cr0
	li r9, 2
	mtctr r8
	li r9, 3
	mtctr r9
4:
	cmpw cr7, r11, r11
	bdnz 4b
	addi r5, r11, -5430
	rlwinm. r4, r5, 19, 8, 25
	rlwinm. r7, r30, 9, 7, 28
	mcrf cr0, cr6
	or. r31, r9, r31
	bl f_callee
	lhz r30, 8(r5)
	extsb r4, r9
	lfs f1, -4(r10)
	li r30, 2
	mtctr r7
	li r9, 3
	mtctr r9
5:
	cmpw cr0, r10, r9
	lwz r30, 0(r31)
	bdnz 5b
	lhz r12, 4(r30)
	bl f_callee
	add. r6, r31, r10
	add r8, r9, r6
	crorc 27, 13, 14
	mcrf cr0, cr2
	stfs f5, -4(r8)
3:
	subf. r11, r9, r10
	add r9, r30, r31
	fneg. f6, f0
	stw r12, -16(r4)
	lha r31, -4(r8)
	fabs. f1, f3
	ori r31, r11, 61006
	cmpwi cr2, r8, 1538
	crandc 20, 17, 27
	rlwinm r4, r3, 14, 20, 22
	mcrxr cr0
	blr
k_end:
f_callee:
	blr
