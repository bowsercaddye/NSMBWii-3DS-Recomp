	.text
	.globl k
k:
	rlwinm r3, r7, 28, 7, 30
	extsh r9, r11
	mcrxr cr7
	lha r12, 4(r5)
	srawi r9, r7, 22
	subf. r10, r5, r4
	neg. r5, r5
	lfs f4, 0(r31)
	stw r3, 16(r4)
	add. r30, r8, r3
	lfs f4, 4(r3)
	blr
k_end:
f_callee:
	blr
