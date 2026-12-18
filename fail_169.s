	.text
	.globl k
k:
	lwz r9, 0(r12)
	subf r3, r4, r5
	fmr. f1, f6
	bl f_callee
	rlwinm. r11, r31, 27, 6, 21
	add. r10, r7, r12
	li r12, 2
	mtctr r6
	li r9, 3
	mtctr r9
1:
	stw r3, 4(r4)
	lwz r8, 0(r9)
	bdnz 1b
	xori r9, r5, 21317
	rlwinm r4, r7, 0, 24, 28
	lha r3, 0(r31)
	addi r12, r5, 7922
	srawi r6, r4, 24
	cmplwi cr2, r4, 32562
	bl f_callee
	lbz r30, 0(r11)
	rlwinm r12, r7, 5, 9, 19
	subf r5, r12, r9
	rlwinm r9, r12, 17, 4, 12
	lfs f1, -4(r8)
	cmplw cr1, r3, r11
	lfs f0, 4(r6)
	add. r10, r6, r8
	addi r4, r11, 30778
	rlwinm r11, r10, 17, 1, 22
	ori r9, r3, 34215
	lha r30, -4(r30)
	mcrf cr2, cr6
	neg r7, r30
	add r9, r31, r9
	beq cr6, 2f
2:
	xori r7, r3, 59419
	mcrf cr6, cr6
	fcmpu cr2, f3, f1
	cmplwi cr2, r9, 9625
	rlwinm r11, r8, 11, 4, 9
	fcmpu cr1, f7, f1
	extsb r9, r10
	cmplwi cr1, r12, 31967
	blr
k_end:
f_callee:
	blr
