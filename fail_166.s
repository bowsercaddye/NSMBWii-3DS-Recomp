	.text
	.globl k
k:
	rlwinm. r12, r6, 27, 8, 15
	cmpw cr2, r9, r12
	fcmpo cr6, f7, f4
	mcrxr cr2
	cmplw cr7, r3, r10
	rlwinm r8, r11, 4, 23, 26
	subf. r30, r10, r10
	rlwinm r6, r4, 1, 14, 27
	cmplwi cr1, r11, 481
	cmplwi cr7, r11, 16759
	mcrf cr7, cr7
	fcmpo cr7, f4, f7
	andi. r11, r10, 35215
	slwi r12, r12, 12
	mcrf cr0, cr1
	cmpwi cr7, r4, 32643
	sth r6, 16(r5)
	or. r8, r30, r7
	sth r30, -4(r4)
	cror 14, 4, 6
	subf. r3, r9, r30
	beq cr6, 1f
	fcmpu cr7, f5, f5
1:
	add. r5, r5, r30
	blr
k_end:
f_callee:
	blr
