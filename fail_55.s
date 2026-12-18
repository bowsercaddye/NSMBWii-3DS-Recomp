	.text
	.globl k
k:
	fcmpu cr0, f1, f3
	stb r7, 0(r9)
	lbz r10, -16(r10)
	rlwinm. r10, r3, 9, 4, 6
	add r8, r9, r11
	cmpwi cr6, r4, 21560
	lha r6, 8(r31)
	stw r8, 8(r9)
	bl f_callee
	and. r7, r5, r31
	add r11, r4, r9
	srwi r12, r10, 14
	mfcr r9
	lfs f7, 4(r31)
	stb r6, 16(r11)
	stfs f1, 4(r7)
	cmplwi cr6, r12, 29897
	subf r6, r30, r7
	crxor 6, 15, 28
	li r11, 2
	mtctr r7
	li r9, 3
	mtctr r9
1:
	cmpw cr2, r31, r9
	bdnz 1b
	mcrxr cr7
	srwi r10, r6, 8
	fcmpo cr0, f2, f7
	li r8, 2
	mtctr r3
	li r9, 3
	mtctr r9
2:
	cmpw cr2, r8, r7
	bdnz 2b
	cmpwi cr0, r6, 21461
	crorc 4, 23, 0
	cmpw cr2, r10, r8
	beq cr6, 3f
3:
	cmpwi cr2, r6, 13329
	add r4, r10, r31
	srwi r3, r4, 20
	mcrxr cr1
	fcmpo cr7, f3, f0
	fcmpu cr6, f5, f5
	stfs f3, -8(r11)
	blr
k_end:
f_callee:
	blr
