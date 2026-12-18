	.text
	.globl k
k:
	fneg. f5, f7
	lfs f7, 8(r4)
	addi r31, r8, 6396
	beq cr0, 1f
	cmpwi cr1, r11, 4919
1:
	fmuls. f4, f0, f1
	rlwinm r4, r8, 16, 13, 15
	mcrf cr6, cr7
	extsb. r10, r6
	stfs f2, -8(r4)
	mcrxr cr7
	subf r9, r8, r10
	li r5, 1
	mtctr r11
	li r9, 3
	mtctr r9
2:
	add. r10, r5, r6
	stw r3, 4(r5)
	bdnz 2b
	neg. r8, r10
	srwi r4, r3, 19
	fcmpu cr6, f0, f0
	cmplwi cr0, r3, 11510
	blr
k_end:
f_callee:
	blr
