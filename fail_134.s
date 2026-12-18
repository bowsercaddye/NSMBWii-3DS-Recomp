	.text
	.globl k
k:
	li r30, 1
	mtctr r31
	li r9, 3
	mtctr r9
1:
	cmpw cr7, r5, r4
	cmpw cr0, r4, r10
	stw r6, 4(r5)
	bdnz 1b
	mcrxr cr2
	slwi r11, r9, 4
	rlwinm. r7, r5, 23, 0, 20
	blt cr0, 2f
	mcrf cr1, cr1
	xori r10, r30, 37467
	cmpwi cr6, r31, 1678
	bl f_callee
	cmplwi cr2, r5, 19999
	mcrf cr7, cr6
2:
	rlwinm r7, r31, 17, 9, 25
	subf. r10, r7, r4
	cror 8, 27, 11
	xor r5, r30, r3
	cmplwi cr7, r9, 1687
	addi r6, r5, -10972
	lha r12, 8(r9)
	fcmpo cr0, f1, f3
	lfs f7, -8(r9)
	srwi r3, r12, 13
	li r6, 1
	mtctr r12
	li r9, 3
	mtctr r9
3:
	stw r11, 4(r9)
	cmpw cr0, r30, r12
	add. r5, r3, r4
	bdnz 3b
	fmuls. f1, f7, f4
	cmpw cr6, r30, r11
	bne cr1, 4f
	mcrf cr0, cr6
	lfs f1, 4(r31)
4:
	cmplwi cr6, r10, 22757
	rlwinm. r8, r5, 7, 12, 29
	stfs f7, -4(r12)
	blr
k_end:
f_callee:
	blr
