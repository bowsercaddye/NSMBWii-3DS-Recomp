	.text
	.globl k
k:
	mcrxr cr6
	srwi r9, r30, 27
	stw r7, -4(r30)
	extsb r9, r4
	cmplw cr0, r7, r3
	lfs f0, -8(r6)
	bl f_callee
	cmpwi cr2, r11, 17359
	add. r6, r4, r9
	lhz r30, 0(r10)
	addi r8, r31, -27001
	fmr. f1, f5
	crxor 26, 2, 15
	subf r9, r9, r10
	xori r6, r4, 49168
	rlwinm. r9, r31, 26, 1, 27
	or r8, r6, r3
	bl f_callee
	stb r31, -4(r5)
	blr
k_end:
f_callee:
	blr
