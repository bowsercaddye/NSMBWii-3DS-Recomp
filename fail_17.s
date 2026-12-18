	.text
	.globl k
k:
	rlwinm r12, r8, 30, 9, 12
	li r30, 1
	mtctr r12
	li r9, 3
	mtctr r9
1:
	add. r30, r9, r6
	lwz r3, 0(r8)
	stw r12, 4(r5)
	bdnz 1b
	cmpw cr0, r30, r30
	li r11, 3
	mtctr r31
	li r9, 3
	mtctr r9
2:
	cmpw cr6, r3, r9
	lwz r31, 0(r5)
	lwz r8, 0(r3)
	bdnz 2b
	stfs f4, -8(r10)
	subf. r8, r11, r4
	sth r4, 16(r3)
	sth r31, 16(r30)
	cmplwi cr7, r6, 5786
	rlwinm. r5, r4, 22, 13, 13
	mcrxr cr6
	bgt cr1, 3f
	cmpwi cr0, r5, 25141
	mcrf cr6, cr1
	ori r11, r4, 653
3:
	rlwinm r11, r31, 27, 26, 29
	ori r10, r6, 9655
	mfcr r30
	mcrf cr0, cr1
	li r7, 1
	mtctr r30
	li r9, 3
	mtctr r9
4:
	add. r30, r4, r12
	add. r30, r6, r7
	bdnz 4b
	li r11, 3
	mtctr r11
	li r9, 3
	mtctr r9
5:
	cmpw cr6, r10, r5
	cmpw cr6, r8, r10
	bdnz 5b
	addi r5, r11, 1382
	rlwinm. r5, r5, 22, 10, 20
	crand 8, 2, 30
	lfs f4, -8(r31)
	subf r8, r4, r11
	rlwinm. r10, r8, 27, 4, 16
	crxor 29, 0, 28
	cntlzw. r3, r11
	blr
k_end:
f_callee:
	blr
