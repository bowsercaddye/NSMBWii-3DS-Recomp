	.text
	.globl k
k:
	srawi r5, r7, 25
	cmplw cr6, r3, r4
	lfs f3, 0(r4)
	lha r8, 12(r10)
	slwi r5, r8, 14
	cmplwi cr7, r5, 2030
	cmplw cr2, r5, r9
	cntlzw. r12, r4
	subf. r4, r3, r6
	addi r3, r30, 6357
	cmpw cr2, r7, r6
	srawi r11, r31, 12
	cmpw cr1, r31, r31
	subf. r5, r30, r30
	blt cr7, 1f
1:
	xor. r11, r3, r7
	mfcr r31
	and. r30, r3, r7
	xor r6, r31, r5
	bl f_callee
	blr
k_end:
f_callee:
	blr
