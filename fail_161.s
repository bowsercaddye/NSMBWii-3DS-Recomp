	.text
	.globl k
k:
	xor. r6, r6, r4
	mcrf cr1, cr6
	fabs. f7, f1
	lbz r30, 12(r12)
	subf. r5, r10, r5
	and r8, r7, r5
	lwz r11, -16(r10)
	addi r3, r4, 27589
	lfs f1, -4(r3)
	srwi r8, r11, 26
	addi r5, r4, -14173
	crxor 0, 26, 27
	rlwinm r31, r5, 30, 22, 22
	li r9, 2
	mtctr r8
	li r9, 3
	mtctr r9
1:
	cmpw cr2, r6, r6
	add. r4, r3, r8
	stw r11, 4(r4)
	bdnz 1b
	slwi r31, r6, 7
	ble cr2, 2f
2:
	lfs f4, 0(r7)
	subf r5, r30, r12
	bgt cr7, 3f
	subf. r31, r3, r9
3:
	bl f_callee
	and r31, r9, r7
	lha r9, -4(r10)
	lha r30, -16(r8)
	stw r12, 16(r9)
	blr
k_end:
f_callee:
	blr
