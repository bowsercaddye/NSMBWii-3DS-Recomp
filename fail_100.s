	.text
	.globl k
k:
	stb r31, -16(r9)
	sth r3, -12(r31)
	lhz r5, 8(r7)
	slwi r30, r10, 23
	lwz r3, -12(r3)
	li r4, 3
	mtctr r3
	li r9, 3
	mtctr r9
1:
	cmpw cr2, r7, r5
	bdnz 1b
	cmplw cr2, r7, r4
	fcmpo cr2, f3, f2
	blt cr7, 2f
	beq cr2, 3f
	li r12, 2
	mtctr r9
	li r9, 3
	mtctr r9
4:
	cmpw cr0, r7, r3
	bdnz 4b
	extsb. r3, r30
	mcrf cr7, cr6
2:
	mcrf cr6, cr2
	ori r3, r11, 21905
	addi r30, r12, -3195
	rlwinm. r4, r30, 22, 4, 20
	mcrf cr2, cr6
	fcmpu cr2, f2, f0
3:
	ori r6, r11, 15997
	blr
k_end:
f_callee:
	blr
