	.text
	.globl k
k:
	cmplwi cr1, r9, 19356
	cmpw cr1, r12, r8
	cmplwi cr2, r7, 9402
	cmpw cr2, r12, r10
	lfs f3, -4(r7)
	subf. r7, r4, r8
	cmpwi cr7, r6, 20344
	lhz r7, 4(r4)
	blr
k_end:
f_callee:
	blr
