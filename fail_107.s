	.text
	.globl k
k:
	xori r7, r9, 9460
	extsh. r5, r5
	rlwinm r8, r7, 15, 5, 18
	subf. r8, r9, r12
	cmplw cr0, r6, r3
	or r5, r12, r11
	lhz r6, -12(r30)
	lhz r8, 0(r6)
	li r7, 1
	mtctr r5
	li r9, 3
	mtctr r9
1:
	add. r11, r8, r11
	stw r11, 4(r7)
	bdnz 1b
	ori r9, r11, 33647
	cmplw cr2, r4, r7
	stfs f2, -8(r10)
	bl f_callee
	andi. r5, r3, 15285
	blr
k_end:
f_callee:
	blr
