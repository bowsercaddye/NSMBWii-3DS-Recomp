	.text
	.globl k
k:
	cmplwi cr6, r6, 17730
	mcrxr cr6
	lfs f2, 4(r5)
	bgt cr1, 1f
	bne cr0, 2f
	lwz r5, 12(r4)
	fadds. f5, f4, f4
	mfcr r12
	beq cr2, 3f
	cmplwi cr7, r9, 19084
	mcrf cr6, cr6
	add. r4, r12, r11
	mcrxr cr2
	slwi r11, r11, 6
	xori r11, r7, 37629
	addi r3, r7, 5635
	srwi r8, r12, 8
	rlwinm r12, r31, 23, 15, 24
	rlwinm. r5, r7, 21, 7, 8
	stfs f2, -8(r5)
	xor r3, r12, r3
	lhz r11, 4(r30)
	mcrf cr1, cr2
	lfs f4, -8(r4)
	stb r4, 12(r5)
2:
	lwz r3, -16(r8)
	rlwinm. r31, r9, 9, 1, 19
	lbz r9, 4(r5)
	lfs f0, -4(r9)
	lwz r7, 12(r3)
1:
	cmpw cr0, r10, r11
3:
	lfs f1, 0(r5)
	add r8, r12, r7
	blr
k_end:
f_callee:
	blr
