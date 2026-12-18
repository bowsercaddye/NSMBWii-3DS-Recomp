	.text
	.globl k
k:
	stb r3, 16(r8)
	lfs f3, 4(r3)
	bl f_callee
	addi r8, r31, 26905
	rlwinm r3, r8, 8, 6, 18
	addi r30, r31, 9994
	andi. r10, r30, 4748
	addi r30, r8, 24267
	crnand 24, 10, 30
	li r30, 2
	mtctr r10
	li r9, 3
	mtctr r9
1:
	cmpw cr7, r8, r6
	lwz r9, 0(r12)
	add. r5, r11, r11
	bdnz 1b
	stb r6, -12(r8)
	crxor 6, 11, 23
	li r4, 2
	mtctr r11
	li r9, 3
	mtctr r9
2:
	cmpw cr2, r4, r12
	bdnz 2b
	bl f_callee
	andi. r5, r8, 15995
	li r9, 1
	mtctr r11
	li r9, 3
	mtctr r9
3:
	cmpw cr6, r30, r12
	bdnz 3b
	subf. r30, r8, r5
	mcrxr cr0
	srawi r9, r3, 6
	fcmpu cr1, f0, f3
	addi r4, r7, 13227
	fabs. f6, f5
	mcrxr cr1
	sth r30, -16(r5)
	cmplwi cr2, r31, 20637
	rlwinm r5, r5, 17, 1, 4
	stfs f4, 4(r7)
	andi. r5, r5, 25890
	blr
k_end:
f_callee:
	blr
