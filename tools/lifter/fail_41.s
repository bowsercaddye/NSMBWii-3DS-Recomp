	.text
	.globl k
k:
	xor. r6, r4, r7
	bl f_callee
	add r9, r5, r3
	fcmpo cr6, f6, f2
	cmpwi cr1, r12, 28097
	srwi r6, r10, 28
	mfcr r4
	andi. r8, r9, 35582
	bl f_callee
	bgt cr1, 1f
	add r31, r8, r12
	cmpwi cr2, r6, 28243
1:
	ori r8, r3, 28411
	li r6, 2
	mtctr r12
	li r9, 3
	mtctr r9
2:
	stw r9, 4(r8)
	cmpw cr2, r7, r5
	bdnz 2b
	stfs f0, -4(r9)
	addi r3, r7, 5921
	li r6, 1
	mtctr r9
	li r9, 3
	mtctr r9
3:
	lwz r6, 0(r3)
	add. r3, r6, r5
	lwz r7, 0(r3)
	bdnz 3b
	rlwinm. r4, r31, 22, 17, 28
	mtcrf 249, r8
	neg r7, r11
	stw r5, -16(r9)
	cmplwi cr6, r5, 26403
	fadds. f5, f6, f5
	ori r30, r3, 48910
	bge cr1, 4f
4:
	subf r11, r3, r9
	xori r7, r31, 8257
	blr
k_end:
f_callee:
	blr
