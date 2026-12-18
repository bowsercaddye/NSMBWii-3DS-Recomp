	.text
	.globl k
k:
	li r30, 1
	mtctr r6
	li r9, 3
	mtctr r9
1:
	stw r31, 4(r3)
	stw r9, 4(r4)
	add. r31, r31, r5
	bdnz 1b
	ori r30, r3, 54817
	rlwinm r3, r12, 31, 0, 3
	add r31, r5, r30
	li r8, 1
	mtctr r6
	li r9, 3
	mtctr r9
2:
	add. r31, r8, r7
	lwz r30, 0(r31)
	lwz r30, 0(r7)
	bdnz 2b
	ble cr2, 3f
	addi r31, r8, 31491
	cmpwi cr1, r31, 257
	or. r10, r8, r9
	subf. r30, r7, r3
	lfs f6, -8(r6)
	bne cr0, 4f
	rlwinm r4, r5, 15, 8, 9
3:
	mcrf cr7, cr6
	li r4, 2
	mtctr r11
	li r9, 3
	mtctr r9
5:
	cmpw cr7, r4, r6
	bdnz 5b
	rlwinm r8, r8, 31, 9, 20
	crand 30, 21, 30
	lha r8, -4(r3)
	lfs f6, 4(r12)
	li r3, 2
	mtctr r8
	li r9, 3
	mtctr r9
6:
	stw r7, 4(r11)
	bdnz 6b
	mcrf cr6, cr0
	neg. r10, r4
	subf. r3, r3, r9
	cmpw cr2, r6, r31
	extsh. r11, r11
4:
	sth r11, -4(r3)
	cmplwi cr7, r10, 24086
	subf r6, r6, r12
	addi r5, r3, -9651
	blr
k_end:
f_callee:
	blr
