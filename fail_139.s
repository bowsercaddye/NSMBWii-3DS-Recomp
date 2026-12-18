	.text
	.globl k
k:
	mcrxr cr7
	subf r6, r9, r9
	fcmpo cr1, f6, f1
	cmpwi cr6, r5, 28931
	subf r31, r10, r10
	subf. r31, r12, r8
	lbz r5, -12(r6)
	xori r7, r3, 14444
	lhz r10, 12(r9)
	blr
k_end:
f_callee:
	blr
