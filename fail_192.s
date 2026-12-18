	.text
	.globl k
k:
	stb r10, -12(r4)
	xori r8, r8, 27037
	add r30, r12, r5
	cmplwi cr2, r9, 16153
	mcrxr cr0
	stw r6, -8(r30)
	mcrf cr1, cr7
	xori r5, r6, 24439
	fmuls. f1, f2, f0
	li r3, 1
	mtctr r30
	li r9, 3
	mtctr r9
1:
	cmpw cr1, r30, r12
	cmpw cr7, r4, r31
	bdnz 1b
	stfs f5, 0(r11)
	beq cr1, 2f
	fcmpo cr2, f6, f7
	neg r4, r7
	mcrf cr0, cr0
	add r7, r9, r9
	and. r10, r30, r8
	li r11, 1
	mtctr r10
	li r9, 3
	mtctr r9
3:
	lwz r3, 0(r30)
	cmpw cr2, r10, r6
	stw r7, 4(r11)
	bdnz 3b
	lha r9, -8(r31)
	rlwinm. r30, r10, 24, 4, 6
	or r8, r10, r11
	extsh r5, r31
	li r9, 1
	mtctr r8
	li r9, 3
	mtctr r9
4:
	add. r9, r4, r8
	bdnz 4b
	bl f_callee
2:
	stfs f6, 0(r5)
	cmpw cr2, r11, r11
	mcrf cr1, cr1
	rlwinm. r31, r6, 23, 2, 13
	stfs f4, 4(r5)
	lfs f5, 4(r6)
	mcrxr cr6
	subf r10, r7, r9
	bl f_callee
	blr
k_end:
f_callee:
	blr
