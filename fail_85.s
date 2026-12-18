	.text
	.globl k
k:
	lwz r11, -4(r9)
	lbz r7, 12(r7)
	bl f_callee
	rlwinm. r11, r10, 25, 10, 19
	stfs f4, 0(r7)
	subf r7, r31, r9
	xori r10, r7, 5359
	addi r4, r4, -23526
	subf. r8, r5, r5
	cmpw cr6, r7, r4
	fabs. f5, f1
	mcrf cr0, cr7
	mcrxr cr7
	srwi r9, r12, 4
	or r3, r31, r31
	bgt cr7, 1f
	fneg. f0, f6
	addi r5, r9, 11065
	lfs f5, 8(r31)
1:
	sth r12, -4(r7)
	blr
k_end:
f_callee:
	blr
