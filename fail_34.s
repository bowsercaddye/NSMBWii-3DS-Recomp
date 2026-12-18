	.text
	.globl k
k:
	mfcr r31
	sth r11, -8(r30)
	stfs f2, 8(r31)
	xor r3, r31, r31
	subf. r3, r10, r8
	li r9, 1
	mtctr r3
	li r9, 3
	mtctr r9
1:
	lwz r6, 0(r12)
	lwz r9, 0(r31)
	bdnz 1b
	subf r10, r10, r3
	lfs f4, -8(r31)
	mcrf cr0, cr0
	cmpwi cr2, r30, 973
	crnand 10, 8, 5
	or. r5, r5, r5
	blt cr1, 2f
	mcrxr cr2
2:
	add. r12, r7, r30
	lfs f3, 4(r9)
	subf r12, r11, r7
	blr
k_end:
f_callee:
	blr
