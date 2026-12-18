	.text
	.globl k
k:
	li r3, 3
	mtctr r31
	li r9, 3
	mtctr r9
1:
	add. r31, r6, r31
	lwz r7, 0(r4)
	add. r5, r3, r3
	bdnz 1b
	bl f_callee
	rlwinm r9, r8, 21, 1, 5
	cmpwi cr6, r10, 484
	lwz r30, -8(r12)
	cmpw cr7, r3, r6
	srwi r10, r30, 21
	mcrf cr2, cr0
	add r8, r8, r31
	srawi r11, r7, 3
	fcmpo cr2, f5, f4
	fadds. f2, f2, f2
	and. r7, r3, r31
	lfs f1, 0(r7)
	cmplwi cr0, r7, 30428
	mcrxr cr0
	ori r4, r9, 41655
	blr
k_end:
f_callee:
	blr
