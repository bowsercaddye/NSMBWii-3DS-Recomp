	.text
	.globl k
k:
	andi. r8, r30, 59942
	li r4, 3
	mtctr r30
	li r9, 3
	mtctr r9
1:
	add. r12, r4, r11
	bdnz 1b
	li r6, 2
	mtctr r6
	li r9, 3
	mtctr r9
2:
	cmpw cr6, r30, r10
	bdnz 2b
	cmplw cr2, r30, r12
	fsubs. f3, f2, f6
	srwi r30, r6, 9
	bl f_callee
	cmplwi cr6, r9, 25420
	cmplwi cr0, r30, 28396
	cmplw cr7, r6, r4
	lfs f5, 0(r10)
	sth r7, -4(r6)
	lfs f3, 8(r9)
	cmplwi cr7, r11, 18402
	rlwinm. r12, r31, 9, 19, 30
	lfs f1, 4(r3)
	sth r8, 12(r11)
	lfs f6, -8(r8)
	cmplwi cr0, r11, 11710
	rlwinm r8, r4, 9, 15, 15
	blr
k_end:
f_callee:
	blr
