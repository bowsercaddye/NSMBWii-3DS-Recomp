	.text
	.globl k
k:
	extsh. r6, r12
	slwi r7, r11, 28
	cmpwi cr6, r7, 27922
	add r8, r8, r4
	li r30, 3
	mtctr r6
	li r9, 3
	mtctr r9
1:
	lwz r12, 0(r6)
	bdnz 1b
	cmpwi cr6, r30, 16436
	add r8, r5, r12
	sth r12, -4(r3)
	srawi r4, r5, 27
	cmplw cr6, r11, r30
	extsb r12, r3
	mcrf cr1, cr2
	bge cr2, 2f
	cmpwi cr7, r10, 4270
	blt cr2, 3f
3:
	li r31, 1
	mtctr r7
	li r9, 3
	mtctr r9
4:
	cmpw cr6, r11, r8
	lwz r11, 0(r9)
	bdnz 4b
	lfs f2, 4(r7)
	blt cr1, 5f
	subf. r5, r12, r7
2:
5:
	sth r10, -4(r4)
	bl f_callee
	blr
k_end:
f_callee:
	blr
