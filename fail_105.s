	.text
	.globl k
k:
	or. r9, r31, r11
	stfs f1, -8(r5)
	cmpw cr6, r11, r3
	addi r30, r31, -13645
	crandc 24, 0, 22
	rlwinm. r10, r11, 28, 21, 26
	xor. r7, r4, r31
	lfs f4, -8(r8)
	mcrf cr2, cr1
	crandc 4, 16, 29
	stfs f2, -8(r4)
	ori r7, r11, 930
	fcmpu cr7, f3, f5
	addi r6, r12, -29779
	lbz r6, -12(r3)
	mcrf cr0, cr6
	cmpwi cr1, r3, 31111
	blr
k_end:
f_callee:
	blr
