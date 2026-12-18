	.text
	.globl k
k:
	bl f_callee
	crand 26, 16, 0
	li r4, 3
	mtctr r5
	li r9, 3
	mtctr r9
1:
	lwz r5, 0(r31)
	stw r5, 4(r7)
	stw r10, 4(r30)
	bdnz 1b
	addi r12, r7, -18774
	cntlzw. r5, r9
	addi r10, r31, -16069
	add. r8, r5, r5
	rlwinm r8, r6, 14, 21, 25
	li r10, 2
	mtctr r4
	li r9, 3
	mtctr r9
2:
	cmpw cr7, r8, r10
	lwz r31, 0(r11)
	bdnz 2b
	lfs f1, 8(r8)
	extsh. r12, r4
	crxor 24, 4, 10
	ble cr2, 3f
	li r5, 1
	mtctr r4
	li r9, 3
	mtctr r9
4:
	cmpw cr0, r4, r30
	cmpw cr1, r11, r31
	bdnz 4b
	lhz r6, 12(r5)
	mcrxr cr1
3:
	subf. r4, r12, r5
	stfs f0, 0(r11)
	mcrf cr1, cr7
	stb r11, -4(r9)
	lwz r11, 4(r11)
	neg r5, r31
	cmpwi cr2, r5, 15790
	bge cr1, 5f
	mcrf cr2, cr7
	lfs f4, -8(r11)
	mcrf cr6, cr2
5:
	lfs f0, 4(r31)
	rlwinm r6, r6, 12, 16, 17
	add. r31, r11, r4
	cmpwi cr7, r7, 26729
	srawi r10, r4, 5
	lhz r10, 8(r31)
	blr
k_end:
f_callee:
	blr
