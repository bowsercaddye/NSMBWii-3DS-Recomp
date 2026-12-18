	.text
	.globl k
k:
	bl f_callee
	fcmpo cr6, f0, f4
	cmpwi cr6, r10, 13695
	cmplw cr2, r12, r11
	addi r31, r5, 22608
	lhz r6, 12(r12)
	fcmpu cr7, f2, f1
	fabs. f7, f7
	add. r12, r11, r10
	neg. r3, r12
	crnor 2, 4, 16
	fcmpo cr0, f4, f0
	rlwinm r31, r9, 5, 10, 22
	lfs f6, -8(r9)
	cmplwi cr1, r30, 21278
	mcrf cr0, cr1
	extsb r7, r8
	andi. r30, r7, 46946
	rlwinm r30, r7, 24, 24, 25
	stb r3, -16(r31)
	subf. r5, r3, r30
	neg r5, r8
	ori r31, r3, 63077
	mcrxr cr1
	lhz r10, -4(r30)
	lfs f4, -4(r9)
	bne cr7, 1f
1:
	subf. r8, r8, r7
	addi r11, r4, -13817
	creqv 16, 15, 2
	blr
k_end:
f_callee:
	blr
