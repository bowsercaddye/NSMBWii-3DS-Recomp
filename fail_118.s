	.text
	.globl k
k:
	stb r30, -8(r6)
	subf r9, r30, r7
	rlwinm. r9, r8, 15, 19, 25
	and r6, r5, r31
	fcmpo cr6, f5, f0
	neg. r6, r10
	bl f_callee
	bne cr0, 1f
	fcmpu cr2, f6, f1
	fadds. f5, f1, f1
	bgt cr6, 2f
	mcrf cr6, cr0
	fcmpu cr7, f3, f7
	lha r30, 8(r4)
	add r8, r8, r9
	xor r9, r5, r30
	li r5, 3
	mtctr r8
	li r9, 3
	mtctr r9
3:
	cmpw cr1, r12, r30
	bdnz 3b
	mfcr r31
	sth r3, 8(r9)
	or r8, r4, r5
	blt cr7, 4f
	add r5, r12, r31
	fcmpu cr2, f7, f6
	bl f_callee
	mcrf cr6, cr6
2:
	bl f_callee
	or. r4, r9, r6
	cmplw cr0, r7, r11
	lbz r30, -4(r3)
	lhz r7, -16(r12)
1:
	lfs f0, 8(r30)
	bl f_callee
4:
	li r10, 1
	mtctr r6
	li r9, 3
	mtctr r9
5:
	add. r7, r7, r9
	stw r11, 4(r11)
	add. r31, r12, r5
	bdnz 5b
	xori r11, r10, 30316
	mcrf cr2, cr1
	mtcrf 78, r10
	fcmpu cr2, f2, f2
	neg r6, r3
	creqv 25, 16, 11
	blr
k_end:
f_callee:
	blr
