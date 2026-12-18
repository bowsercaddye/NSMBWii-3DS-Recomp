	.text
	.globl k
k:
	li r9, 1
	mtctr r6
	li r9, 3
	mtctr r9
1:
	cmpw cr1, r11, r6
	add. r30, r3, r4
	stw r10, 4(r7)
	bdnz 1b
	fcmpo cr6, f6, f2
	bne cr6, 2f
	cmpw cr7, r3, r11
	li r7, 2
	mtctr r10
	li r9, 3
	mtctr r9
3:
	add. r5, r9, r4
	bdnz 3b
	crnor 14, 13, 19
	andi. r30, r11, 5400
	addi r10, r11, 22819
	ble cr6, 4f
	fcmpu cr0, f1, f4
	cmplwi cr6, r9, 16757
	stfs f6, 8(r11)
	addi r30, r10, -11838
4:
	li r12, 1
	mtctr r11
	li r9, 3
	mtctr r9
5:
	cmpw cr0, r10, r10
	bdnz 5b
	rlwinm. r4, r4, 17, 4, 5
	crnor 18, 26, 6
	fcmpo cr6, f7, f6
	cmpw cr6, r9, r8
	fcmpo cr1, f2, f1
	lha r6, 12(r10)
	fcmpo cr2, f1, f5
	fcmpo cr7, f4, f2
	andi. r8, r12, 30207
	cmpw cr6, r12, r11
2:
	stw r7, -4(r3)
	crorc 16, 30, 14
	bne cr6, 6f
6:
	bl f_callee
	add. r10, r10, r4
	blr
k_end:
f_callee:
	blr
