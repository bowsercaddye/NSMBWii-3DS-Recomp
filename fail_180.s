	.text
	.globl k
k:
	li r6, 2
	mtctr r9
	li r9, 3
	mtctr r9
1:
	add. r8, r31, r31
	stw r5, 4(r5)
	lwz r9, 0(r7)
	bdnz 1b
	fabs. f4, f1
	crnor 0, 7, 19
	stw r8, 0(r9)
	cmpwi cr2, r5, 23939
	bne cr0, 2f
	lfs f4, 0(r9)
	mcrf cr0, cr2
2:
	fcmpu cr7, f7, f4
	lfs f3, 0(r5)
	addi r3, r6, 32702
	bgt cr7, 3f
	bl f_callee
	cmpwi cr6, r8, 17795
	andi. r6, r4, 18703
	stfs f4, 4(r31)
	srwi r5, r8, 27
	stfs f6, -4(r30)
3:
	mfcr r8
	fcmpu cr0, f6, f2
	lfs f3, -8(r12)
	li r3, 3
	mtctr r12
	li r9, 3
	mtctr r9
4:
	cmpw cr0, r11, r31
	bdnz 4b
	srwi r9, r9, 15
	cmpwi cr0, r10, 9301
	andi. r11, r9, 2815
	lfs f0, 8(r5)
	rlwinm r5, r8, 6, 12, 17
	cmplwi cr6, r3, 4310
	mcrf cr6, cr7
	mcrf cr0, cr6
	or r3, r31, r3
	sth r31, 12(r11)
	rlwinm r5, r10, 6, 14, 23
	fcmpo cr7, f5, f7
	stw r7, 0(r7)
	addi r12, r9, 12811
	crxor 12, 7, 14
	xori r9, r12, 22051
	subf r3, r5, r30
	blr
k_end:
f_callee:
	blr
