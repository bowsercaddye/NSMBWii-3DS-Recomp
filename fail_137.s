	.text
	.globl k
k:
	cmpw cr2, r12, r11
	neg. r10, r7
	cmplwi cr0, r9, 21982
	lfs f1, 4(r30)
	cmpwi cr1, r11, 12111
	crxor 17, 25, 3
	mcrxr cr6
	addi r11, r3, 17356
	stb r11, -12(r7)
	creqv 25, 8, 12
	blr
k_end:
f_callee:
	blr
