	.text
	.globl k
k:
	or r31, r12, r8
	cmpwi cr7, r11, 10979
	fsubs. f2, f2, f4
	lfs f0, 4(r30)
	srawi r7, r11, 0
	fsubs. f5, f1, f0
	li r8, 2
	mtctr r12
	li r9, 3
	mtctr r9
1:
	cmpw cr6, r11, r3
	stw r30, 4(r10)
	bdnz 1b
	cmpw cr1, r5, r31
	fcmpu cr2, f6, f5
	mtcrf 103, r9
	bne cr1, 2f
	stfs f0, 8(r8)
	subf. r4, r6, r8
	xor r4, r10, r4
	stfs f0, 4(r4)
	li r7, 1
	mtctr r5
	li r9, 3
	mtctr r9
3:
	add. r7, r4, r4
	lwz r31, 0(r9)
	stw r31, 4(r10)
	bdnz 3b
	lwz r10, -12(r9)
	mcrxr cr1
	subf r31, r11, r31
	add r3, r31, r9
	add. r7, r10, r9
	srwi r31, r31, 12
	mtcrf 27, r12
	blt cr6, 4f
	sth r11, -12(r5)
	cmpwi cr7, r6, 27028
	stfs f6, -8(r30)
	cmpwi cr0, r30, 21839
	addi r7, r4, 18465
	lfs f4, 0(r8)
	cmplwi cr6, r8, 1385
2:
	mcrf cr1, cr1
	li r9, 1
	mtctr r8
	li r9, 3
	mtctr r9
5:
	lwz r6, 0(r7)
	bdnz 5b
	mcrf cr2, cr2
	mcrxr cr6
4:
	srawi r8, r5, 15
	rlwinm r8, r11, 11, 4, 8
	stb r8, -4(r11)
	bl f_callee
	blr
k_end:
f_callee:
	blr
