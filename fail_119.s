	.text
	.globl k
k:
	stfs f1, 8(r12)
	cmplwi cr1, r3, 27888
	li r30, 2
	mtctr r3
	li r9, 3
	mtctr r9
1:
	cmpw cr6, r7, r31
	lwz r30, 0(r7)
	stw r6, 4(r7)
	bdnz 1b
	cmpw cr0, r10, r4
	stfs f6, -8(r9)
	beq cr7, 2f
	fcmpo cr6, f2, f4
	cmpw cr2, r30, r3
	mcrf cr6, cr0
	addi r5, r4, -25881
2:
	rlwinm r4, r4, 17, 1, 29
	mcrxr cr7
	bl f_callee
	lwz r8, 0(r12)
	srwi r5, r30, 29
	add r30, r30, r4
	lwz r10, 12(r11)
	blr
k_end:
f_callee:
	blr
