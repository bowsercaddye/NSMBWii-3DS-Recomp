	.text
	.globl k
k:
	lwz r7, 8(r10)
	fcmpu cr0, f5, f7
	cmplw cr0, r12, r10
	subf r30, r5, r5
	addi r8, r8, -23134
	lfs f0, -4(r12)
	rlwinm r11, r3, 18, 26, 30
	addi r30, r11, 2444
	bl f_callee
	lbz r7, -16(r11)
	lbz r6, 8(r4)
	cmplwi cr0, r6, 28304
	stw r30, 4(r8)
	crorc 31, 13, 31
	lbz r12, -8(r5)
	cmpw cr1, r5, r7
	or r10, r7, r4
	subf. r3, r12, r6
	lfs f3, -4(r3)
	andi. r10, r9, 10334
	ble cr6, 1f
	sth r10, -16(r3)
	rlwinm. r3, r12, 31, 19, 22
1:
	bne cr6, 2f
	bge cr2, 3f
	ble cr6, 4f
	blt cr1, 5f
5:
	blt cr0, 6f
3:
	fcmpo cr7, f1, f2
4:
	li r12, 2
	mtctr r5
	li r9, 3
	mtctr r9
7:
	cmpw cr1, r30, r5
	stw r31, 4(r30)
	lwz r6, 0(r8)
	bdnz 7b
	ble cr7, 8f
8:
	lfs f5, -8(r7)
2:
	lfs f3, 8(r3)
6:
	add. r10, r10, r6
	srawi r7, r5, 6
	rlwinm r12, r9, 2, 8, 16
	blr
k_end:
f_callee:
	blr
