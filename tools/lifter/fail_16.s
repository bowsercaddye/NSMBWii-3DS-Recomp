	.text
	.globl k
k:
	lbz r9, -12(r12)
	fcmpu cr2, f2, f3
	cmplw cr7, r3, r7
	mtcrf 156, r3
	lfs f7, -4(r12)
	slwi r11, r4, 21
	lfs f4, -4(r7)
	addi r5, r7, 19067
	addi r31, r7, -26897
	cmplw cr1, r8, r12
	andi. r3, r4, 65073
	mcrxr cr1
	add. r4, r30, r6
	addi r8, r3, 29690
	cmpw cr1, r9, r6
	bl f_callee
	rlwinm. r3, r31, 6, 21, 30
	cmpwi cr0, r7, 3490
	lfs f3, 0(r6)
	blr
k_end:
f_callee:
	blr
