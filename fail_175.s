	.text
	.globl k
k:
	fcmpo cr2, f6, f2
	fcmpu cr6, f1, f6
	mcrf cr6, cr6
	cmplw cr0, r10, r12
	stfs f1, 0(r31)
	fcmpu cr7, f5, f6
	srwi r9, r12, 0
	stb r10, -4(r31)
	fsubs. f7, f3, f1
	cmplwi cr6, r10, 19011
	lwz r30, 4(r31)
	xori r4, r8, 31397
	extsb. r9, r4
	addi r11, r10, -29879
	and r5, r4, r8
	mcrf cr1, cr6
	mcrxr cr0
	blr
k_end:
f_callee:
	blr
