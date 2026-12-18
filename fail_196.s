	.text
	.globl k
k:
	mcrxr cr6
	and r10, r7, r4
	bne cr7, 1f
	mcrxr cr2
1:
	stb r31, 4(r8)
	stb r12, 4(r7)
	addi r7, r6, 7149
	cmpwi cr0, r6, 30202
	fcmpo cr1, f7, f6
	lfs f0, 4(r31)
	cmplw cr1, r11, r30
	mcrf cr0, cr6
	subf. r4, r7, r7
	li r4, 3
	mtctr r5
	li r9, 3
	mtctr r9
2:
	stw r12, 4(r3)
	add. r9, r7, r6
	add. r11, r3, r7
	bdnz 2b
	stfs f3, 4(r12)
	mcrxr cr6
	rlwinm r10, r5, 4, 24, 26
	mcrxr cr6
	addi r4, r31, 1726
	cmplwi cr6, r31, 2574
	stb r4, 16(r31)
	sth r3, -8(r4)
	blr
k_end:
f_callee:
	blr
