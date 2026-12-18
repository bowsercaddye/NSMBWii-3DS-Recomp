	.text
	.globl k
k:
	bl f_callee
	rlwinm. r10, r5, 17, 5, 11
	fcmpo cr2, f5, f1
	subf. r5, r4, r4
	mcrf cr7, cr2
	extsh. r10, r30
	add r31, r12, r31
	stfs f6, -4(r30)
	lha r3, 4(r8)
	lbz r7, -4(r4)
	lfs f1, 8(r6)
	add. r30, r12, r3
	ori r8, r7, 22469
	cmpwi cr2, r9, 32665
	andi. r12, r9, 50725
	subf. r31, r5, r9
	add r10, r7, r10
	mfcr r8
	lfs f6, -4(r10)
	mcrf cr2, cr2
	lwz r12, 4(r30)
	extsh r5, r30
	stb r9, -4(r11)
	subf r11, r8, r6
	xori r5, r10, 55879
	fneg. f0, f1
	addi r10, r5, -23548
	lha r7, 8(r12)
	blr
k_end:
f_callee:
	blr
