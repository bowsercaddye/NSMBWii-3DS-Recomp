	.text
	.globl k
k:
	cmpw cr0, r9, r9
	slwi r6, r7, 5
	stfs f2, 8(r12)
	mcrf cr2, cr0
	srawi r31, r9, 6
	mcrxr cr1
	fcmpu cr7, f0, f0
	bl f_callee
	rlwinm. r8, r12, 18, 3, 28
	ble cr0, 1f
1:
	mcrxr cr0
	add. r5, r9, r6
	fcmpo cr1, f0, f0
	fabs. f5, f4
	blr
k_end:
f_callee:
	blr
