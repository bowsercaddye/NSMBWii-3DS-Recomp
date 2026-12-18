	.text
	.globl k
k:
	addi r10, r4, -12770
	lha r3, 8(r7)
	add r31, r4, r4
	lfs f6, 8(r10)
	slwi r6, r30, 24
	extsh. r7, r8
	mcrxr cr1
	or. r31, r31, r11
	beq cr7, 1f
	stb r5, 12(r6)
	li r6, 3
	mtctr r10
	li r9, 3
	mtctr r9
2:
	lwz r3, 0(r30)
	stw r7, 4(r12)
	stw r4, 4(r10)
	bdnz 2b
	neg r7, r10
	neg r4, r9
	xor. r3, r5, r8
	mtcrf 43, r6
	srawi r10, r12, 9
	and. r12, r6, r11
	rlwinm. r9, r31, 4, 9, 20
	cmplw cr7, r3, r31
	bge cr1, 3f
	fcmpo cr0, f1, f2
	bgt cr6, 4f
	mcrf cr2, cr7
	li r3, 2
	mtctr r31
	li r9, 3
	mtctr r9
5:
	cmpw cr7, r5, r5
	stw r8, 4(r5)
	bdnz 5b
	stb r3, 0(r10)
	mcrf cr7, cr1
	subf. r30, r6, r7
	xor. r3, r10, r9
	mcrf cr2, cr2
	srawi r4, r6, 30
1:
	mcrxr cr0
	subf. r9, r10, r9
3:
	fcmpo cr7, f2, f2
	mfcr r11
4:
	fmr. f3, f5
	blr
k_end:
f_callee:
	blr
