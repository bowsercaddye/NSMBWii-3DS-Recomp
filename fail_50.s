	.text
	.globl k
k:
	addi r30, r10, -3378
	li r6, 2
	mtctr r10
	li r9, 3
	mtctr r9
1:
	stw r12, 4(r5)
	add. r8, r6, r3
	bdnz 1b
	rlwinm. r12, r3, 10, 1, 17
	fcmpu cr7, f2, f6
	add r7, r9, r5
	and r30, r12, r5
	crand 24, 21, 7
	stfs f0, -8(r11)
	xori r7, r5, 425
	mcrxr cr2
	lbz r8, -16(r31)
	crorc 8, 13, 14
	fcmpu cr7, f5, f5
	lfs f1, -8(r8)
	and. r4, r12, r7
	and. r8, r12, r3
	mcrf cr2, cr2
	beq cr1, 2f
2:
	add. r8, r9, r8
	blt cr7, 3f
3:
	and r12, r7, r31
	stb r11, -16(r5)
	blr
k_end:
f_callee:
	blr
