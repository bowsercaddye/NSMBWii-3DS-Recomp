	.text
	.globl k
k:
	cmpwi cr2, r12, 27190
	or. r12, r5, r9
	cmplwi cr2, r10, 22539
	mtcrf 197, r7
	blt cr1, 1f
	mtcrf 152, r3
	lfs f5, -8(r3)
1:
	mcrf cr6, cr2
	subf r5, r31, r11
	blr
k_end:
f_callee:
	blr
