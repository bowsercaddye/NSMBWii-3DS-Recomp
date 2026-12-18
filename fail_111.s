	.text
	.globl k
k:
	or. r3, r6, r5
	extsh r7, r5
	bl f_callee
	stb r5, 0(r5)
	extsh. r31, r3
	mfcr r3
	xori r9, r8, 37658
	creqv 31, 1, 19
	srwi r31, r31, 10
	ori r5, r4, 63167
	rlwinm r9, r31, 25, 14, 14
	li r5, 3
	mtctr r11
	li r9, 3
	mtctr r9
1:
	cmpw cr0, r31, r5
	lwz r3, 0(r4)
	bdnz 1b
	add r11, r11, r12
	beq cr1, 2f
	mcrxr cr2
	crxor 18, 22, 6
	bge cr6, 3f
	li r11, 2
	mtctr r7
	li r9, 3
	mtctr r9
4:
	cmpw cr6, r7, r30
	add. r4, r5, r31
	add. r3, r3, r10
	bdnz 4b
	lfs f7, -8(r3)
2:
	srwi r7, r30, 23
	cmplwi cr0, r12, 29378
	cmplwi cr7, r30, 12347
	cmpw cr2, r10, r5
	add. r31, r6, r7
	fcmpu cr6, f6, f6
	subf. r10, r7, r30
	srawi r7, r11, 0
	fmr. f7, f2
	rlwinm. r6, r8, 6, 21, 23
	andi. r4, r9, 30300
3:
	mcrxr cr1
	xori r6, r8, 2642
	blr
k_end:
f_callee:
	blr
