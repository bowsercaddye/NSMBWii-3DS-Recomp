	.text
	.globl k
k:
	mcrxr cr7
	lfs f2, 0(r6)
	ori r8, r3, 8769
	cmpw cr2, r6, r30
	bl f_callee
	fcmpu cr6, f7, f1
	rlwinm r8, r7, 14, 16, 31
	mcrxr cr0
	blr
k_end:
f_callee:
	blr
