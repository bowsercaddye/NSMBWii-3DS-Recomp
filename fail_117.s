	.text
	.globl k
k:
	crnand 12, 22, 4
	lha r31, 12(r30)
	subf r8, r12, r12
	cmpwi cr2, r30, 23577
	subf r11, r12, r6
	fcmpu cr2, f0, f4
	andi. r11, r30, 11062
	crxor 7, 1, 9
	neg r4, r8
	add r3, r9, r9
	bgt cr7, 1f
	mfcr r3
1:
	mcrxr cr7
	srwi r31, r12, 24
	andi. r9, r7, 53532
	addi r3, r11, 12481
	addi r9, r11, -19981
	or. r12, r12, r7
	subf r30, r6, r10
	addi r11, r6, -5544
	and r12, r3, r6
	lbz r30, 0(r31)
	blr
k_end:
f_callee:
	blr
