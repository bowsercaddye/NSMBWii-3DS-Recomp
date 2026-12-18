	.text
	.globl k
k:
	add r11, r4, r10
	cmpwi cr2, r5, 14187
	fcmpu cr1, f7, f3
	or. r3, r31, r30
	rlwinm r4, r30, 15, 22, 23
	cmpwi cr2, r10, 3935
	li r6, 3
	mtctr r6
	li r9, 3
	mtctr r9
1:
	stw r31, 4(r6)
	lwz r4, 0(r7)
	cmpw cr7, r30, r30
	bdnz 1b
	fneg. f5, f0
	srawi r8, r12, 16
	lfs f1, 8(r11)
	or r9, r30, r8
	cmplwi cr1, r31, 3849
	cmplw cr7, r3, r30
	mcrf cr7, cr1
	mcrxr cr2
	beq cr6, 2f
2:
	stb r11, 8(r7)
	addi r4, r6, -19612
	blr
k_end:
f_callee:
	blr
