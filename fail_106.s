	.text
	.globl k
k:
	rlwinm r30, r4, 12, 16, 25
	add r11, r30, r31
	mcrxr cr6
	lfs f3, 4(r8)
	add r11, r30, r3
	cmpwi cr0, r9, 10459
	addi r8, r4, 16444
	fsubs. f1, f4, f7
	rlwinm. r8, r3, 30, 3, 15
	cmpw cr0, r8, r10
	li r10, 2
	mtctr r8
	li r9, 3
	mtctr r9
1:
	stw r31, 4(r8)
	bdnz 1b
	srwi r31, r31, 2
	xori r31, r31, 32734
	cmpwi cr2, r8, 29631
	mcrxr cr6
	crorc 18, 10, 1
	addi r30, r5, -25329
	extsh r3, r12
	rlwinm. r9, r9, 8, 24, 28
	bl f_callee
	add. r8, r4, r8
	ble cr6, 2f
	slwi r6, r30, 8
	xor r8, r8, r12
	lhz r7, 16(r10)
	lfs f3, 4(r5)
	subf. r6, r3, r8
	add. r5, r11, r3
	cmpw cr7, r4, r9
	extsh r5, r10
2:
	crnor 26, 11, 26
	blr
k_end:
f_callee:
	blr
