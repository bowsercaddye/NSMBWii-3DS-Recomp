	.text
	.globl k
k:
	ble cr7, 1f
1:
	li r6, 1
	mtctr r6
	li r9, 3
	mtctr r9
2:
	lwz r3, 0(r10)
	add. r11, r5, r5
	bdnz 2b
	lfs f2, 0(r5)
	mcrxr cr7
	extsb r8, r31
	mcrxr cr0
	li r10, 2
	mtctr r3
	li r9, 3
	mtctr r9
3:
	stw r3, 4(r7)
	add. r6, r30, r7
	stw r3, 4(r30)
	bdnz 3b
	subf. r3, r3, r5
	mcrxr cr1
	rlwinm. r6, r11, 19, 0, 2
	addi r7, r3, -6222
	addi r9, r9, 19894
	stfs f0, 4(r9)
	sth r10, -16(r3)
	stfs f6, 0(r9)
	bl f_callee
	blr
k_end:
f_callee:
	blr
