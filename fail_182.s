	.text
	.globl k
k:
	li r12, 3
	mtctr r3
	li r9, 3
	mtctr r9
1:
	stw r31, 4(r4)
	stw r30, 4(r12)
	stw r11, 4(r11)
	bdnz 1b
	rlwinm. r4, r6, 26, 1, 26
	cmpw cr0, r3, r3
	lfs f0, -8(r10)
	or r5, r8, r10
	li r4, 1
	mtctr r11
	li r9, 3
	mtctr r9
2:
	lwz r4, 0(r3)
	add. r4, r6, r30
	bdnz 2b
	xori r30, r31, 27328
	crnor 0, 6, 11
	fcmpu cr6, f5, f5
	bl f_callee
	cmpw cr2, r8, r3
	cntlzw r31, r6
	stb r8, 8(r9)
	blr
k_end:
f_callee:
	blr
