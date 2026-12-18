	.text
	.globl k
k:
	xori r3, r31, 26074
	bl f_callee
	lbz r5, 4(r11)
	stb r7, -12(r5)
	bl f_callee
	rlwinm r11, r30, 13, 22, 30
	bne cr2, 1f
1:
	rlwinm. r3, r30, 13, 7, 13
	creqv 29, 7, 4
	li r11, 2
	mtctr r12
	li r9, 3
	mtctr r9
2:
	lwz r30, 0(r5)
	add. r31, r7, r11
	bdnz 2b
	addi r4, r12, 27882
	lfs f2, 8(r10)
	mcrxr cr6
	stfs f3, -4(r6)
	crorc 15, 5, 1
	neg r3, r4
	li r7, 1
	mtctr r7
	li r9, 3
	mtctr r9
3:
	stw r6, 4(r6)
	add. r5, r31, r30
	bdnz 3b
	slwi r8, r5, 28
	lfs f7, -8(r10)
	add r8, r6, r31
	subf. r7, r9, r5
	lfs f7, 0(r8)
	blr
k_end:
f_callee:
	blr
