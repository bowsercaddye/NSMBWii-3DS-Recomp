	.text
	.globl k
k:
	stw r10, -8(r10)
	li r30, 1
	mtctr r7
	li r9, 3
	mtctr r9
1:
	cmpw cr0, r3, r3
	cmpw cr7, r3, r30
	bdnz 1b
	addi r9, r4, -10385
	li r31, 1
	mtctr r5
	li r9, 3
	mtctr r9
2:
	add. r6, r11, r30
	bdnz 2b
	extsh. r8, r7
	mcrxr cr1
	li r11, 2
	mtctr r12
	li r9, 3
	mtctr r9
3:
	stw r3, 4(r30)
	stw r11, 4(r9)
	cmpw cr6, r5, r6
	bdnz 3b
	ori r11, r12, 16684
	cmplwi cr6, r31, 5780
	mfcr r30
	lhz r31, -16(r12)
	lha r11, 16(r30)
	fmr. f1, f0
	andi. r12, r31, 57762
	cmplw cr7, r9, r4
	subf. r5, r8, r3
	extsh. r10, r4
	cmplwi cr0, r9, 26960
	bl f_callee
	blr
k_end:
f_callee:
	blr
