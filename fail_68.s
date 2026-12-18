	.text
	.globl k
k:
	cmplwi cr2, r11, 1368
	mcrf cr7, cr2
	crnand 30, 23, 29
	fcmpu cr0, f6, f7
	xori r7, r12, 9990
	li r3, 2
	mtctr r5
	li r9, 3
	mtctr r9
1:
	add. r7, r10, r30
	bdnz 1b
	creqv 30, 12, 1
	bl f_callee
	lbz r9, 0(r7)
	andi. r7, r5, 56739
	fadds. f4, f5, f0
	addi r4, r4, -16060
	mcrf cr6, cr2
	bl f_callee
	cmpw cr7, r4, r3
	cmpwi cr2, r12, 8679
	add r5, r11, r6
	addi r5, r5, -25562
	sth r31, -8(r10)
	ble cr1, 2f
	addi r30, r10, 13723
	mcrf cr7, cr2
	mcrf cr2, cr2
	lhz r9, 12(r4)
	mcrf cr2, cr6
	srwi r10, r6, 14
	xor r30, r3, r10
2:
	addi r10, r3, -9475
	rlwinm. r5, r7, 12, 2, 12
	subf r8, r4, r5
	mcrf cr1, cr0
	blr
k_end:
f_callee:
	blr
