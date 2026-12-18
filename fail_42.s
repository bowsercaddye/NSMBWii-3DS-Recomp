	.text
	.globl k
k:
	stfs f0, 0(r6)
	lfs f4, -4(r4)
	subf r11, r6, r9
	addi r4, r4, 15350
	ori r7, r3, 44726
	lfs f2, 4(r6)
	or r30, r7, r7
	neg r11, r31
	mcrxr cr2
	addi r31, r30, 17968
	mcrxr cr6
	stfs f4, -4(r7)
	mcrf cr0, cr6
	andi. r11, r6, 46036
	extsh. r12, r12
	fmuls. f3, f4, f0
	lwz r12, 0(r5)
	bl f_callee
	mfcr r10
	fcmpu cr0, f0, f4
	add. r30, r5, r6
	andi. r8, r12, 36177
	addi r12, r3, 3368
	ori r3, r5, 1522
	mcrf cr2, cr1
	mcrf cr0, cr0
	blr
k_end:
f_callee:
	blr
