	.text
	.globl k
k:
	bl f_callee
	andi. r30, r7, 8080
	rlwinm r7, r4, 16, 8, 13
	rlwinm r9, r8, 4, 9, 30
	mcrxr cr6
	stw r6, -4(r6)
	rlwinm r4, r11, 9, 4, 5
	sth r6, -8(r3)
	mcrxr cr0
	bgt cr6, 1f
	stb r12, -16(r11)
	li r3, 3
	mtctr r7
	li r9, 3
	mtctr r9
2:
	add. r8, r7, r8
	bdnz 2b
	lfs f5, 0(r30)
	li r30, 1
	mtctr r5
	li r9, 3
	mtctr r9
3:
	lwz r5, 0(r6)
	stw r12, 4(r30)
	add. r30, r31, r10
	bdnz 3b
	cror 1, 21, 22
	xori r10, r12, 4698
	li r11, 2
	mtctr r31
	li r9, 3
	mtctr r9
4:
	cmpw cr6, r12, r5
	cmpw cr7, r31, r7
	bdnz 4b
	creqv 0, 11, 29
	slwi r30, r31, 3
	li r11, 1
	mtctr r7
	li r9, 3
	mtctr r9
5:
	cmpw cr6, r3, r6
	add. r11, r12, r5
	bdnz 5b
	xor. r9, r11, r3
	bl f_callee
	lwz r11, 4(r10)
	lwz r12, 8(r3)
	fcmpo cr2, f2, f1
	bl f_callee
	fcmpo cr6, f6, f7
	rlwinm r31, r5, 16, 23, 25
	cmpwi cr0, r12, 17072
	fsubs. f5, f2, f4
1:
	crxor 4, 9, 5
	lfs f6, 4(r3)
	rlwinm r8, r30, 19, 12, 31
	crnand 1, 7, 18
	addi r6, r4, 6816
	fcmpo cr0, f6, f5
	mcrf cr2, cr6
	bl f_callee
	cmplw cr2, r9, r7
	blr
k_end:
f_callee:
	blr
