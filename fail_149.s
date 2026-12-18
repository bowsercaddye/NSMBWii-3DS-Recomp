	.text
	.globl k
k:
	rlwinm r30, r6, 24, 2, 31
	lbz r10, 4(r10)
	fneg. f3, f5
	lfs f1, 0(r12)
	crnor 9, 18, 8
	lha r9, 4(r10)
	cmplwi cr2, r3, 7534
	rlwinm r3, r4, 3, 4, 26
	subf. r6, r5, r12
	fcmpu cr7, f5, f7
	fcmpu cr2, f0, f0
	xor. r5, r5, r10
	bgt cr6, 1f
1:
	cmpwi cr0, r4, 18089
	fcmpo cr1, f3, f5
	andi. r11, r6, 6815
	mcrxr cr7
	add r10, r8, r31
	blr
k_end:
f_callee:
	blr
