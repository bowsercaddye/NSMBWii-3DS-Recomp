	.text
	.globl k
k:
	cmplw cr6, r9, r9
	li r9, 3
	mtctr r7
	li r9, 3
	mtctr r9
1:
	add. r8, r5, r3
	add. r4, r7, r9
	cmpw cr7, r4, r31
	bdnz 1b
	add r3, r30, r11
	add r31, r10, r8
	lfs f1, -4(r4)
	stfs f0, 8(r12)
	li r30, 2
	mtctr r31
	li r9, 3
	mtctr r9
2:
	stw r7, 4(r30)
	lwz r9, 0(r10)
	bdnz 2b
	subf. r31, r6, r6
	xori r3, r4, 61666
	extsb r8, r10
	ori r10, r12, 55030
	fcmpu cr1, f7, f1
	xor. r4, r4, r9
	bl f_callee
	blr
k_end:
f_callee:
	blr
