	.text
	.globl k
k:
	cmplw cr6, r3, r5
	rlwinm. r30, r3, 20, 15, 22
	lwz r9, 16(r30)
	mcrf cr7, cr2
	or. r31, r8, r8
	srwi r10, r11, 25
	li r6, 1
	mtctr r8
	li r9, 3
	mtctr r9
1:
	lwz r11, 0(r9)
	lwz r5, 0(r7)
	cmpw cr7, r4, r9
	bdnz 1b
	lha r11, -8(r31)
	addi r30, r30, -1180
	addi r3, r3, -2774
	lfs f4, -8(r30)
	stfs f6, 8(r7)
	li r11, 3
	mtctr r31
	li r9, 3
	mtctr r9
2:
	add. r10, r4, r11
	cmpw cr1, r30, r9
	bdnz 2b
	rlwinm r12, r9, 0, 4, 8
	mcrxr cr7
	cmplwi cr0, r4, 30835
	mcrf cr6, cr2
	blr
k_end:
f_callee:
	blr
