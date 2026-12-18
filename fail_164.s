	.text
	.globl k
k:
	rlwinm r6, r7, 25, 4, 27
	cror 0, 23, 5
	bl f_callee
	lfs f6, 8(r6)
	slwi r30, r6, 1
	ble cr6, 1f
	andi. r31, r3, 1415
	bne cr7, 2f
	cmpwi cr2, r31, 3575
	li r10, 2
	mtctr r12
	li r9, 3
	mtctr r9
3:
	stw r12, 4(r5)
	bdnz 3b
	xori r30, r6, 39642
	sth r12, -16(r6)
	cmpwi cr6, r11, 2109
2:
	addi r12, r12, -16194
1:
	subf r5, r3, r31
	stfs f6, -8(r7)
	blr
k_end:
f_callee:
	blr
