	.text
	.globl k
k:
	and r7, r30, r6
	sth r3, 0(r4)
	add. r8, r10, r7
	rlwinm r12, r12, 30, 15, 17
	srawi r5, r31, 29
	srawi r31, r9, 25
	addi r10, r9, -19062
	fneg. f0, f3
	crand 13, 4, 12
	li r12, 3
	mtctr r4
	li r9, 3
	mtctr r9
1:
	cmpw cr0, r6, r5
	bdnz 1b
	subf r31, r8, r6
	li r30, 1
	mtctr r31
	li r9, 3
	mtctr r9
2:
	lwz r5, 0(r31)
	cmpw cr6, r4, r10
	add. r6, r11, r4
	bdnz 2b
	rlwinm r4, r30, 26, 0, 30
	lbz r8, -16(r7)
	cntlzw r4, r12
	bl f_callee
	mcrf cr7, cr2
	subf. r11, r6, r10
	beq cr7, 3f
	bl f_callee
	bl f_callee
	stb r30, -12(r12)
	stw r7, -8(r31)
	subf r8, r6, r12
3:
	cror 28, 3, 20
	rlwinm r10, r10, 28, 2, 15
	blr
k_end:
f_callee:
	blr
