	.text
	.globl k
k:
	lha r8, -4(r8)
	xori r30, r12, 39039
	cmpw cr7, r5, r30
	mcrf cr7, cr7
	fcmpu cr2, f5, f1
	cmpwi cr7, r10, 29247
	lfs f5, -8(r30)
	li r7, 2
	mtctr r31
	li r9, 3
	mtctr r9
1:
	add. r10, r5, r12
	stw r30, 4(r6)
	lwz r11, 0(r31)
	bdnz 1b
	creqv 21, 5, 5
	and r7, r30, r7
	li r4, 3
	mtctr r3
	li r9, 3
	mtctr r9
2:
	lwz r3, 0(r4)
	bdnz 2b
	add r31, r6, r31
	or r10, r7, r9
	crnor 26, 0, 31
	subf. r7, r31, r8
	and r10, r6, r12
	add r4, r7, r12
	srawi r10, r7, 24
	rlwinm r31, r30, 11, 10, 29
	bl f_callee
	bl f_callee
	mcrxr cr6
	blr
k_end:
f_callee:
	blr
