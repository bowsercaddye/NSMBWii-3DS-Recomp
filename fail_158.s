	.text
	.globl k
k:
	rlwinm r10, r3, 14, 10, 14
	li r12, 1
	mtctr r10
	li r9, 3
	mtctr r9
1:
	stw r31, 4(r12)
	bdnz 1b
	stb r31, 8(r9)
	mcrf cr1, cr0
	cmplw cr2, r7, r8
	lha r30, -4(r4)
	subf r31, r3, r11
	sth r8, 12(r7)
	lfs f0, 0(r31)
	blt cr0, 2f
	or. r8, r30, r7
	mcrxr cr6
	and r5, r5, r31
	cmplwi cr0, r6, 30340
	subf. r10, r5, r11
	mcrf cr6, cr1
	cmpwi cr0, r11, 30670
	fcmpu cr7, f1, f4
	li r5, 3
	mtctr r5
	li r9, 3
	mtctr r9
3:
	stw r30, 4(r6)
	bdnz 3b
	add r10, r6, r5
2:
	mcrxr cr6
	blt cr2, 4f
	srwi r9, r31, 0
4:
	slwi r9, r30, 13
	bl f_callee
	lha r9, -8(r7)
	blr
k_end:
f_callee:
	blr
