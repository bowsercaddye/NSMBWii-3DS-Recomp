	.text
	.globl k
k:
	fcmpo cr1, f5, f5
	crxor 2, 7, 1
	fmuls. f0, f7, f6
	slwi r8, r30, 21
	sth r12, -12(r11)
	lfs f2, -8(r10)
	cmpwi cr7, r6, 7784
	extsb r7, r31
	stfs f6, 4(r3)
	li r5, 2
	mtctr r11
	li r9, 3
	mtctr r9
1:
	stw r30, 4(r31)
	cmpw cr1, r7, r4
	stw r7, 4(r12)
	bdnz 1b
	andi. r3, r8, 34040
	addi r12, r8, 18923
	addi r31, r31, -26874
	cmplw cr6, r5, r31
	blr
k_end:
f_callee:
	blr
