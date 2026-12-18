	.text
	.globl k
k:
	cmpwi cr7, r31, 18410
	bne cr0, 1f
	slwi r7, r11, 8
	bgt cr0, 2f
	lfs f2, 0(r5)
	lfs f1, -8(r30)
	lfs f4, 8(r4)
	xor. r9, r9, r4
	cmpw cr2, r4, r8
	li r4, 2
	mtctr r9
	li r9, 3
	mtctr r9
3:
	add. r10, r12, r12
	lwz r5, 0(r30)
	bdnz 3b
2:
	srawi r3, r7, 19
1:
	add r11, r6, r4
	sth r7, 16(r12)
	lfs f6, 4(r10)
	bl f_callee
	blr
k_end:
f_callee:
	blr
