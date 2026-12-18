	.text
	.globl k
k:
	mfcr r3
	cmpwi cr1, r5, 8133
	subf. r8, r9, r9
	cmpw cr6, r10, r10
	li r6, 1
	mtctr r6
	li r9, 3
	mtctr r9
1:
	cmpw cr2, r7, r4
	cmpw cr6, r7, r12
	lwz r10, 0(r30)
	bdnz 1b
	fneg. f2, f2
	subf r7, r11, r11
	add r6, r4, r8
	cmplwi cr1, r9, 15710
	crandc 2, 5, 7
	lwz r3, 0(r10)
	mcrxr cr0
	fmuls. f2, f7, f3
	slwi r8, r8, 29
	add r9, r11, r7
	addi r7, r10, 17222
	li r5, 3
	mtctr r4
	li r9, 3
	mtctr r9
2:
	cmpw cr7, r5, r12
	cmpw cr0, r3, r3
	add. r6, r31, r5
	bdnz 2b
	fcmpu cr6, f2, f4
	mtcrf 46, r30
	bl f_callee
	fmr. f3, f6
	ori r10, r30, 19270
	mcrf cr2, cr6
	subf r9, r3, r12
	li r10, 2
	mtctr r5
	li r9, 3
	mtctr r9
3:
	cmpw cr0, r6, r7
	stw r4, 4(r3)
	add. r4, r8, r10
	bdnz 3b
	crorc 8, 23, 29
	cmpwi cr0, r30, 17294
	mcrf cr2, cr0
	cmplw cr0, r10, r3
	ble cr1, 4f
	li r12, 2
	mtctr r5
	li r9, 3
	mtctr r9
5:
	stw r9, 4(r6)
	bdnz 5b
	rlwinm. r5, r6, 7, 1, 16
	ori r7, r12, 45474
	li r30, 3
	mtctr r5
	li r9, 3
	mtctr r9
6:
	lwz r7, 0(r7)
	stw r3, 4(r31)
	bdnz 6b
	subf. r4, r6, r30
	cmpw cr1, r8, r7
	cmpwi cr7, r4, 27826
4:
	crnor 3, 9, 5
	blr
k_end:
f_callee:
	blr
