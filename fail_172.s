	.text
	.globl k
k:
	cmpw cr2, r5, r9
	li r12, 2
	mtctr r10
	li r9, 3
	mtctr r9
1:
	add. r11, r31, r5
	add. r6, r30, r5
	cmpw cr1, r9, r8
	bdnz 1b
	mcrxr cr0
	mcrf cr6, cr1
	cror 8, 4, 22
	extsh r7, r30
	xor. r4, r31, r7
	rlwinm. r9, r3, 25, 1, 20
	rlwinm r10, r31, 15, 0, 1
	bge cr6, 2f
	mcrf cr0, cr1
	mcrf cr1, cr1
	bgt cr6, 3f
	cmplwi cr0, r11, 1066
	mcrxr cr7
	mcrf cr0, cr7
	lha r3, 0(r31)
	or. r31, r7, r8
	lha r8, -8(r12)
	cmplwi cr6, r6, 16175
2:
	lhz r11, -8(r4)
	li r7, 2
	mtctr r7
	li r9, 3
	mtctr r9
4:
	stw r12, 4(r12)
	lwz r5, 0(r7)
	bdnz 4b
	mcrxr cr2
	fcmpo cr1, f0, f3
	mcrxr cr2
	cntlzw r3, r30
	fcmpo cr7, f1, f7
	subf r11, r7, r6
	cmplwi cr0, r31, 19483
	fabs. f6, f4
	fabs. f3, f7
	bl f_callee
	ori r5, r6, 39038
	cmplw cr0, r30, r10
3:
	addi r10, r30, -24719
	blr
k_end:
f_callee:
	blr
