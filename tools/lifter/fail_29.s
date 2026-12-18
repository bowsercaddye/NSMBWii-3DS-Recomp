	.text
	.globl k
k:
	lfs f3, -4(r9)
	mcrxr cr7
	bl f_callee
	add r8, r4, r30
	andi. r5, r9, 24538
	xor r12, r12, r7
	bl f_callee
	stb r6, 8(r4)
	andi. r9, r6, 50415
	cmplwi cr1, r12, 4137
	cmplw cr1, r30, r10
	mcrxr cr1
	srawi r8, r8, 2
	blr
k_end:
f_callee:
	blr
