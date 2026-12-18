	.text
	.globl k
k:
	bl f_callee
	addi r9, r11, -26355
	xor. r11, r30, r3
	stfs f2, 4(r12)
	addi r10, r4, 31733
	bl f_callee
	slwi r31, r7, 2
	subf r30, r7, r8
	mcrf cr7, cr6
	add r30, r31, r8
	cmplw cr2, r7, r5
	mcrxr cr7
	blr
k_end:
f_callee:
	blr
