	.text
	.globl k
k:
	li r5, 3
	mtctr r9
	li r9, 3
	mtctr r9
1:
	stw r3, 4(r30)
	add. r4, r10, r8
	bdnz 1b
	andi. r12, r5, 13361
	crnor 14, 21, 7
	mcrxr cr0
	xori r4, r8, 51788
	stfs f2, 4(r9)
	creqv 9, 12, 13
	cmpwi cr2, r11, 12083
	blr
k_end:
f_callee:
	blr
