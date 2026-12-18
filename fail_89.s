	.text
	.globl k
k:
	subf. r8, r7, r11
	fmuls. f5, f0, f4
	bgt cr7, 1f
	mcrf cr0, cr7
	ori r31, r12, 37360
	srwi r5, r5, 31
	ori r11, r4, 47581
	rlwinm r12, r5, 3, 1, 12
	ble cr2, 2f
	xor r9, r10, r11
	subf r12, r6, r11
	blt cr1, 3f
	fneg. f5, f4
	cmplw cr6, r7, r4
	rlwinm r31, r30, 23, 28, 29
	li r10, 3
	mtctr r10
	li r9, 3
	mtctr r9
4:
	cmpw cr2, r12, r31
	bdnz 4b
1:
	add r5, r10, r9
	li r12, 3
	mtctr r31
	li r9, 3
	mtctr r9
5:
	lwz r10, 0(r7)
	bdnz 5b
2:
	crorc 16, 23, 18
	bl f_callee
	bl f_callee
	cmpwi cr1, r11, 476
	stfs f1, 4(r5)
	bne cr6, 6f
	addi r12, r8, -32564
3:
	lwz r30, -16(r4)
	xor r10, r4, r12
6:
	lfs f2, -8(r12)
	bl f_callee
	mcrf cr6, cr1
	mfcr r11
	addi r9, r31, -21978
	bl f_callee
	srawi r10, r12, 20
	blr
k_end:
f_callee:
	blr
