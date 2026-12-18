	.text
	.globl k
k:
	rlwinm. r30, r6, 1, 19, 24
	rlwinm. r7, r31, 25, 3, 18
	fcmpu cr0, f0, f0
	cmplw cr0, r10, r5
	lha r3, 4(r31)
	crxor 28, 28, 12
	mcrxr cr6
	blt cr6, 1f
	lfs f0, -4(r8)
	slwi r6, r7, 19
	mcrf cr0, cr2
	stfs f5, -4(r9)
	lha r12, 0(r10)
	lfs f6, 8(r4)
	add r7, r30, r6
	addi r8, r4, 4889
	fcmpo cr0, f0, f6
	srwi r12, r4, 21
	addi r7, r8, -23062
	stfs f5, 4(r5)
1:
	creqv 30, 13, 31
	add. r7, r7, r11
	bl f_callee
	bl f_callee
	srawi r4, r3, 10
	crnand 21, 22, 8
	and r7, r5, r8
	stfs f1, 0(r3)
	bl f_callee
	blr
k_end:
f_callee:
	blr
