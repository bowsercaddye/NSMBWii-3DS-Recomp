	.text
	.globl k
k:
	fcmpu cr2, f0, f6
	or r8, r30, r12
	lbz r11, -16(r3)
	addi r12, r12, -17578
	cmpw cr7, r9, r3
	mcrxr cr2
	lwz r12, 12(r10)
	lbz r31, -4(r10)
	subf r9, r4, r12
	lhz r31, 16(r4)
	srawi r12, r11, 2
	lbz r9, 4(r7)
	lhz r31, 12(r3)
	subf r7, r31, r7
	cmplwi cr6, r3, 28327
	addi r9, r30, 3921
	cmplwi cr0, r31, 8051
	mcrxr cr2
	fcmpo cr7, f4, f0
	cmplwi cr2, r7, 8711
	or r11, r30, r7
	mcrxr cr0
	lfs f2, 8(r5)
	bge cr7, 1f
	addi r8, r3, 26922
	fcmpu cr6, f1, f2
	mtcrf 54, r9
1:
	cmplwi cr1, r11, 1322
	lfs f7, 0(r6)
	crxor 13, 5, 1
	blr
k_end:
f_callee:
	blr
