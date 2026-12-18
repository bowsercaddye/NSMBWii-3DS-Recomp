	.text
	.globl k
k:
	addi r4, r7, -16560
	rlwinm r12, r3, 10, 11, 25
	lfs f4, 8(r12)
	fcmpu cr1, f3, f4
	lhz r30, -4(r31)
	lbz r5, 0(r9)
	lbz r5, 4(r7)
	li r31, 1
	mtctr r3
	li r9, 3
	mtctr r9
1:
	add. r12, r12, r6
	stw r9, 4(r4)
	lwz r3, 0(r9)
	bdnz 1b
	add r11, r4, r11
	xor r4, r11, r8
	mcrxr cr7
	rlwinm. r5, r9, 23, 20, 23
	andi. r11, r10, 10886
	sth r11, 12(r3)
	andi. r12, r11, 16316
	cntlzw. r9, r4
	rlwinm r31, r11, 5, 26, 27
	or r12, r12, r6
	mfcr r6
	ori r6, r4, 54272
	subf. r4, r30, r30
	add r3, r31, r5
	blr
k_end:
f_callee:
	blr
