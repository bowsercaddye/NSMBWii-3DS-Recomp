	.text
	.globl k
k:
	cmplwi cr1, r8, 15773
	li r30, 3
	mtctr r11
	li r9, 3
	mtctr r9
1:
	add. r9, r8, r4
	cmpw cr6, r8, r8
	bdnz 1b
	cmplwi cr7, r12, 6974
	rlwinm. r9, r7, 11, 6, 18
	lfs f6, 0(r31)
	rlwinm r9, r3, 30, 10, 12
	rlwinm. r5, r9, 30, 6, 29
	lfs f4, -4(r4)
	mcrf cr7, cr7
	addi r12, r10, 5654
	fadds. f0, f0, f7
	stb r7, 16(r10)
	subf r7, r5, r9
	mcrxr cr0
	stw r5, 12(r4)
	li r7, 3
	mtctr r6
	li r9, 3
	mtctr r9
2:
	stw r6, 4(r4)
	bdnz 2b
	beq cr7, 3f
	mcrxr cr7
3:
	lfs f2, 0(r3)
	slwi r11, r4, 6
	subf r30, r12, r10
	mfcr r11
	creqv 23, 20, 25
	stw r12, -12(r10)
	blr
k_end:
f_callee:
	blr
