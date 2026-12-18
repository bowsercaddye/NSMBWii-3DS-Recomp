	.text
	.globl k
k:
	bne cr0, 1f
	cmplwi cr7, r11, 26731
	mcrxr cr2
	srwi r31, r12, 19
	cmpw cr6, r3, r11
	mcrf cr0, cr1
	extsh. r8, r11
	xor r30, r4, r31
	li r5, 1
	mtctr r4
	li r9, 3
	mtctr r9
2:
	lwz r8, 0(r31)
	lwz r8, 0(r8)
	bdnz 2b
	mfcr r30
	and. r11, r9, r10
1:
	rlwinm. r8, r10, 5, 6, 30
	bl f_callee
	fadds. f4, f3, f1
	mcrxr cr1
	lfs f6, 0(r5)
	or. r31, r6, r11
	cmplwi cr6, r31, 32474
	cmpwi cr1, r31, 14209
	fcmpu cr6, f3, f5
	bge cr7, 3f
	lha r4, 0(r11)
	cmpw cr2, r11, r30
	lfs f0, -4(r7)
3:
	lfs f3, 4(r7)
	blt cr0, 4f
	bne cr6, 5f
	cmplwi cr2, r9, 3069
5:
	addi r6, r5, 18696
4:
	and r30, r4, r30
	blr
k_end:
f_callee:
	blr
