	.text
	.globl k
k:
	xor. r30, r12, r7
	bne cr6, 1f
	or r6, r30, r4
	mcrf cr2, cr7
	or. r31, r10, r12
	cmpwi cr2, r31, 20938
	mcrxr cr1
	add r8, r3, r5
	cror 26, 18, 2
	mcrf cr6, cr0
1:
	stw r3, -12(r10)
	ori r4, r6, 38379
	bne cr1, 2f
	li r8, 1
	mtctr r10
	li r9, 3
	mtctr r9
3:
	add. r30, r5, r12
	cmpw cr0, r8, r31
	add. r30, r8, r10
	bdnz 3b
	ble cr6, 4f
	lhz r8, 4(r4)
	cror 20, 25, 8
	extsb r4, r3
	lhz r11, 4(r31)
	rlwinm. r9, r4, 13, 14, 23
2:
	mcrxr cr7
	xori r12, r11, 2852
	fadds. f1, f1, f7
	bl f_callee
	lhz r5, 16(r10)
	rlwinm r3, r10, 2, 4, 16
	extsh. r5, r9
	stb r10, 12(r8)
	rlwinm r11, r3, 20, 7, 23
	li r6, 2
	mtctr r11
	li r9, 3
	mtctr r9
5:
	add. r5, r11, r3
	lwz r11, 0(r11)
	lwz r8, 0(r9)
	bdnz 5b
	fcmpu cr2, f6, f5
	srawi r7, r4, 17
4:
	lwz r9, 4(r5)
	addi r11, r7, 15395
	mcrf cr2, cr7
	blr
k_end:
f_callee:
	blr
