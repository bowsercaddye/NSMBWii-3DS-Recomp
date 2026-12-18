	.text
	.globl k
k:
	fcmpu cr7, f7, f1
	crand 9, 20, 21
	rlwinm. r10, r31, 5, 6, 26
	cmplwi cr2, r10, 16050
	crorc 22, 16, 9
	rlwinm r12, r11, 22, 15, 19
	subf r4, r4, r31
	bl f_callee
	add. r3, r8, r10
	blr
k_end:
f_callee:
	blr
