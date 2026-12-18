	.text
	.globl k
k:
	mcrf cr2, cr2
	cmplwi cr0, r3, 27410
	rlwinm r9, r11, 4, 4, 17
	rlwinm r31, r12, 17, 23, 26
	srawi r6, r8, 1
	extsh. r30, r6
	bl f_callee
	cmpw cr2, r6, r31
	subf. r31, r31, r8
	cmpwi cr6, r5, 1514
	lha r12, -12(r6)
	cmpwi cr2, r30, 664
	blr
k_end:
f_callee:
	blr
