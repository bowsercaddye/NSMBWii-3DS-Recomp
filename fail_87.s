	.text
	.globl k
k:
	lfs f1, -8(r10)
	lfs f7, -4(r12)
	rlwinm. r9, r8, 27, 17, 26
	subf r3, r3, r5
	stw r10, -8(r9)
	mcrxr cr2
	cmpw cr0, r6, r12
	lhz r30, 0(r8)
	add r10, r7, r9
	blr
k_end:
f_callee:
	blr
