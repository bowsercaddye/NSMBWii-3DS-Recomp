	.text
	.globl k
k:
	xori r31, r31, 27983
	addi r31, r9, -23012
	lfs f4, 8(r9)
	andi. r5, r6, 41374
	addi r10, r6, -24155
	rlwinm. r6, r11, 16, 1, 18
	subf r4, r3, r11
	fmr. f7, f1
	blr
k_end:
f_callee:
	blr
