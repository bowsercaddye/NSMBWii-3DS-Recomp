	.text
	.globl k
k:
	or. r7, r11, r6
	mcrxr cr2
	bne cr1, 1f
	fcmpu cr2, f6, f0
	add. r8, r6, r31
	stb r6, -4(r12)
	rlwinm r11, r11, 16, 2, 3
	srwi r3, r5, 3
	li r10, 1
	mtctr r6
	li r9, 3
	mtctr r9
2:
	add. r8, r31, r4
	lwz r11, 0(r31)
	bdnz 2b
	ori r9, r11, 36677
	add. r5, r8, r4
	cmplw cr1, r6, r30
1:
	cmpwi cr1, r8, 22552
	rlwinm. r5, r5, 26, 12, 20
	mcrxr cr6
	bgt cr2, 3f
	mcrxr cr0
	lwz r12, 12(r3)
	crand 23, 3, 9
	bgt cr2, 4f
4:
	lfs f4, -4(r10)
	cror 1, 21, 22
	extsh. r6, r30
	crxor 30, 24, 25
3:
	rlwinm. r12, r12, 22, 1, 12
	blr
k_end:
f_callee:
	blr
