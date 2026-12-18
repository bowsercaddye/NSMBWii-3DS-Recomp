	.text
	.globl k
k:
	cmpw cr6, r11, r8
	lwz r10, 8(r10)
	fneg. f1, f6
	lbz r3, -8(r30)
	cmpw cr1, r6, r11
	add. r8, r6, r7
	cmplwi cr0, r8, 23613
	mfcr r9
	lfs f7, 4(r4)
	li r9, 3
	mtctr r12
	li r9, 3
	mtctr r9
1:
	add. r11, r7, r30
	cmpw cr1, r4, r9
	bdnz 1b
	add r3, r12, r10
	addi r10, r31, -24705
	rlwinm. r10, r30, 12, 11, 24
	rlwinm. r6, r30, 24, 0, 3
	lfs f5, 8(r30)
	cmpw cr6, r6, r10
	cmpw cr6, r4, r8
	crnor 20, 10, 25
	blr
k_end:
f_callee:
	blr
