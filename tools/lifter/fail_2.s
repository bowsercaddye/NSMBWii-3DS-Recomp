	.text
	.globl k
k:
	rlwinm. r30, r30, 27, 9, 12
	cmplw cr1, r6, r31
	xori r3, r3, 10834
	lfs f1, -4(r30)
	xor. r3, r3, r12
	add. r11, r9, r30
	subf. r10, r11, r7
	cmplw cr2, r30, r6
	and. r5, r4, r3
	andi. r5, r9, 12795
	lhz r12, -4(r12)
	srwi r6, r6, 15
	stfs f4, -8(r6)
	li r5, 3
	mtctr r3
	li r9, 3
	mtctr r9
1:
	stw r6, 4(r9)
	lwz r4, 0(r12)
	cmpw cr1, r10, r3
	bdnz 1b
	stb r30, -12(r10)
	bge cr1, 2f
	rlwinm r5, r3, 21, 7, 16
	cmplwi cr6, r3, 891
	mcrxr cr1
	add. r5, r5, r3
	cmplwi cr6, r4, 15536
	andi. r5, r5, 10735
	lfs f3, 0(r11)
2:
	fcmpo cr0, f3, f2
	cmpw cr7, r31, r9
	rlwinm. r31, r12, 24, 9, 14
	mcrxr cr6
	blr
k_end:
f_callee:
	blr
