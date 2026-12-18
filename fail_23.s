	.text
	.globl k
k:
	mcrf cr0, cr2
	cmplw cr6, r5, r7
	crnand 20, 20, 13
	crxor 9, 19, 6
	cmpwi cr6, r5, 19851
	lfs f6, -8(r5)
	bgt cr0, 1f
1:
	fmr. f0, f4
	rlwinm. r8, r4, 0, 2, 25
	beq cr2, 2f
	li r11, 3
	mtctr r12
	li r9, 3
	mtctr r9
3:
	add. r10, r31, r3
	add. r7, r5, r30
	bdnz 3b
	cmplwi cr2, r31, 188
2:
	xori r6, r3, 35447
	cmpw cr0, r31, r3
	ori r31, r12, 55685
	neg r6, r6
	blr
k_end:
f_callee:
	blr
