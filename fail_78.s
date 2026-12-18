	.text
	.globl k
k:
	add r4, r3, r12
	crnor 8, 28, 30
	and. r10, r31, r11
	cmpwi cr0, r11, 16504
	add. r7, r11, r11
	mcrf cr2, cr2
	sth r31, -12(r11)
	cmplw cr6, r5, r11
	sth r6, -16(r3)
	blr
k_end:
f_callee:
	blr
