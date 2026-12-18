	.text
	.globl k
k:
	mtcrf 166, r9
	bl f_callee
	subf. r4, r7, r6
	srwi r30, r10, 3
	addi r31, r9, -22777
	lbz r31, 12(r10)
	slwi r10, r9, 1
	cmpwi cr6, r3, 1104
	crandc 6, 2, 6
	add r12, r5, r30
	xor. r7, r31, r6
	blr
k_end:
f_callee:
	blr
