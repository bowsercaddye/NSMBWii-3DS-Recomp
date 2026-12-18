	.text
	.globl k
k:
	addi r6, r10, 25787
	crnor 7, 19, 27
	fcmpu cr0, f4, f5
	mcrf cr1, cr6
	li r7, 1
	mtctr r4
	li r9, 3
	mtctr r9
1:
	stw r5, 4(r31)
	cmpw cr1, r31, r5
	bdnz 1b
	rlwinm r8, r7, 13, 22, 29
	li r4, 3
	mtctr r4
	li r9, 3
	mtctr r9
2:
	lwz r5, 0(r12)
	stw r30, 4(r6)
	bdnz 2b
	mcrxr cr2
	srwi r6, r12, 29
	cmplwi cr7, r31, 26391
	ble cr6, 3f
	li r8, 3
	mtctr r31
	li r9, 3
	mtctr r9
4:
	add. r9, r4, r8
	bdnz 4b
	mcrxr cr2
	lfs f3, -4(r4)
	lfs f4, 4(r3)
	stb r6, -8(r7)
3:
	add r31, r9, r9
	mcrf cr0, cr7
	neg. r31, r12
	mcrf cr1, cr2
	mcrxr cr1
	mcrxr cr0
	li r10, 3
	mtctr r3
	li r9, 3
	mtctr r9
5:
	lwz r12, 0(r3)
	add. r31, r10, r9
	stw r10, 4(r12)
	bdnz 5b
	cmpw cr7, r30, r3
	lfs f7, -4(r31)
	mcrxr cr1
	stb r11, -4(r5)
	crand 29, 28, 23
	blr
k_end:
f_callee:
	blr
