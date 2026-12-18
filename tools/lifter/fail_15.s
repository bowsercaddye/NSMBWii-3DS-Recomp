	.text
	.globl k
k:
	ori r12, r7, 54896
	and. r7, r31, r10
	cmpw cr7, r9, r7
	lfs f1, 4(r9)
	lwz r10, -16(r3)
	crorc 27, 13, 4
	cmpwi cr1, r5, 32708
	add r4, r11, r30
	rlwinm. r11, r7, 6, 9, 15
	rlwinm r3, r5, 17, 14, 17
	neg. r4, r4
	sth r30, 12(r30)
	lha r12, 8(r8)
	rlwinm. r31, r3, 31, 24, 29
	bl f_callee
	bl f_callee
	fabs. f1, f6
	blr
k_end:
f_callee:
	blr
