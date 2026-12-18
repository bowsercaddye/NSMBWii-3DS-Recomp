	.text
	.globl k
k:
	lfs f0, -8(r10)
	subf r9, r31, r9
	add r7, r7, r4
	mcrxr cr1
	bl f_callee
	cmplwi cr6, r11, 22241
	li r4, 3
	mtctr r12
	li r9, 3
	mtctr r9
1:
	cmpw cr7, r10, r3
	bdnz 1b
	cror 1, 4, 31
	li r31, 2
	mtctr r9
	li r9, 3
	mtctr r9
2:
	add. r8, r6, r5
	add. r12, r11, r8
	bdnz 2b
	cmpwi cr0, r7, 22792
	mcrf cr7, cr1
	srwi r7, r8, 7
	rlwinm r6, r11, 17, 2, 25
	subf. r3, r9, r3
	subf. r11, r30, r30
	bl f_callee
	xori r4, r7, 46408
	srawi r4, r9, 2
	fcmpu cr1, f7, f5
	lha r8, 8(r30)
	cmpwi cr0, r5, 6778
	addi r31, r12, 25183
	cmpw cr7, r3, r10
	crorc 1, 30, 26
	srwi r7, r30, 4
	add r12, r31, r10
	addi r3, r11, 12618
	blr
k_end:
f_callee:
	blr
