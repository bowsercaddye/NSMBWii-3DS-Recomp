	.text
	.globl k
k:
	stb r6, 16(r11)
	mcrxr cr6
	li r5, 2
	mtctr r9
	li r9, 3
	mtctr r9
1:
	stw r3, 4(r5)
	stw r8, 4(r12)
	add. r12, r8, r31
	bdnz 1b
	beq cr1, 2f
	add. r6, r6, r8
	stb r3, 4(r30)
	cntlzw. r7, r12
	fcmpo cr6, f2, f3
	extsb. r4, r5
	lhz r7, 0(r10)
	rlwinm. r6, r30, 16, 3, 20
	mcrf cr1, cr0
	subf r4, r4, r31
	bl f_callee
	stb r6, 12(r6)
	subf r8, r12, r31
	fmuls. f4, f7, f4
	stfs f2, -8(r12)
	addi r5, r10, -29218
2:
	xori r9, r5, 24220
	blr
k_end:
f_callee:
	blr
