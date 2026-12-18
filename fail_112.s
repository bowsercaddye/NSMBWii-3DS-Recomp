	.text
	.globl k
k:
	ori r3, r8, 8662
	ori r8, r6, 52959
	mcrxr cr6
	bge cr2, 1f
	andi. r8, r10, 21743
1:
	bl f_callee
	li r7, 2
	mtctr r3
	li r9, 3
	mtctr r9
2:
	lwz r4, 0(r12)
	stw r3, 4(r7)
	bdnz 2b
	subf r7, r7, r3
	li r31, 3
	mtctr r11
	li r9, 3
	mtctr r9
3:
	lwz r10, 0(r11)
	bdnz 3b
	lwz r3, -4(r4)
	mcrf cr0, cr1
	bne cr0, 4f
	add. r5, r5, r8
	subf r4, r4, r8
4:
	lfs f3, 0(r8)
	blt cr0, 5f
	ori r11, r31, 46014
	bl f_callee
5:
	stfs f7, 4(r3)
	lfs f1, 4(r10)
	blr
k_end:
f_callee:
	blr
