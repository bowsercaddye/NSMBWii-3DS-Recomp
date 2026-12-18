	.text
	.globl k
k:
	lfs f3, 0(r3)
	bge cr7, 1f
	lfs f0, 8(r5)
	neg r6, r6
	bl f_callee
	crnor 31, 23, 21
	mfcr r9
	mcrf cr7, cr6
	cmplw cr6, r6, r12
	bgt cr2, 2f
	mfcr r9
	cmplwi cr2, r9, 7571
	lha r12, 12(r11)
	beq cr2, 3f
	fcmpu cr1, f5, f6
	fcmpo cr0, f2, f7
	lwz r7, -8(r30)
3:
	mfcr r7
	stfs f0, 8(r9)
	cmpw cr7, r3, r10
	li r6, 2
	mtctr r30
	li r9, 3
	mtctr r9
4:
	lwz r31, 0(r8)
	add. r12, r5, r11
	bdnz 4b
	lwz r4, 12(r8)
	cmpwi cr0, r31, 24795
	lfs f7, 0(r7)
	fmuls. f4, f7, f6
	neg. r12, r9
	li r9, 2
	mtctr r30
	li r9, 3
	mtctr r9
5:
	stw r12, 4(r10)
	stw r4, 4(r3)
	cmpw cr6, r5, r11
	bdnz 5b
2:
	mcrxr cr6
	stb r8, -12(r6)
1:
	srwi r12, r8, 7
	mcrxr cr7
	mtcrf 232, r9
	blr
k_end:
f_callee:
	blr
