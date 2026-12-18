	.text
	.globl k
k:
	bgt cr7, 1f
	cmpwi cr0, r5, 29286
	bl f_callee
	cmpw cr0, r9, r9
	andi. r5, r9, 39064
	bge cr7, 2f
	lfs f6, 0(r31)
2:
	creqv 21, 29, 22
	subf. r8, r7, r5
1:
	fcmpu cr2, f0, f2
	lha r31, 0(r3)
	blr
k_end:
f_callee:
	blr
