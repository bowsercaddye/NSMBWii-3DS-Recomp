	.text
	.globl k
k:
	add r12, r8, r5
	add. r11, r11, r4
	lbz r12, 0(r31)
	li r10, 1
	mtctr r4
	li r9, 3
	mtctr r9
1:
	add. r3, r11, r5
	bdnz 1b
	cmplw cr6, r30, r31
	slwi r4, r10, 17
	crorc 15, 26, 24
	bl f_callee
	ble cr2, 2f
	srwi r8, r10, 14
	stw r10, -4(r3)
	rlwinm r8, r5, 30, 2, 8
	sth r31, -4(r7)
	cmpw cr6, r30, r6
	fcmpu cr7, f3, f4
	cmplwi cr6, r9, 10527
2:
	stw r9, -16(r31)
	xori r5, r7, 20464
	or. r12, r30, r9
	cmpw cr0, r30, r8
	crand 4, 25, 18
	add. r7, r10, r9
	subf r9, r3, r10
	or. r6, r5, r31
	mcrf cr6, cr7
	blr
k_end:
f_callee:
	blr
