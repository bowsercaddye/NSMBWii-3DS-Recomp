	.text
	.globl k
k:
	li r12, 1
	mtctr r31
	li r9, 3
	mtctr r9
1:
	add. r6, r5, r6
	add. r5, r12, r4
	bdnz 1b
	bl f_callee
	lfs f1, 4(r4)
	subf r6, r3, r3
	cmpwi cr2, r5, 17774
	lfs f1, 0(r6)
	li r4, 1
	mtctr r12
	li r9, 3
	mtctr r9
2:
	cmpw cr6, r11, r7
	bdnz 2b
	li r12, 1
	mtctr r9
	li r9, 3
	mtctr r9
3:
	lwz r12, 0(r3)
	lwz r5, 0(r8)
	bdnz 3b
	mcrf cr0, cr7
	extsb. r7, r30
	mcrxr cr2
	addi r3, r4, 8254
	rlwinm. r7, r5, 8, 10, 19
	ori r6, r31, 4508
	blr
k_end:
f_callee:
	blr
