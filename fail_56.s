	.text
	.globl k
k:
	and. r6, r7, r30
	cmplwi cr6, r6, 16502
	cmplw cr1, r4, r4
	cmplw cr6, r4, r10
	li r7, 3
	mtctr r30
	li r9, 3
	mtctr r9
1:
	stw r11, 4(r10)
	bdnz 1b
	subf. r7, r4, r8
	lfs f0, 0(r12)
	mfcr r12
	bl f_callee
	lbz r7, -16(r31)
	rlwinm. r4, r11, 16, 16, 28
	lfs f7, -4(r30)
	add r8, r5, r7
	addi r12, r8, 279
	fcmpu cr0, f1, f4
	ori r5, r31, 36418
	cmpw cr2, r4, r30
	blr
k_end:
f_callee:
	blr
