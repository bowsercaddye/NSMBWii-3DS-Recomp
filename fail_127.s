	.text
	.globl k
k:
	stw r10, -12(r31)
	sth r4, -8(r11)
	bne cr6, 1f
	cmpwi cr6, r11, 20831
	lha r5, 0(r30)
	mcrxr cr6
	subf r12, r11, r11
	creqv 22, 18, 8
	slwi r8, r30, 16
	lfs f1, -4(r4)
1:
	li r9, 1
	mtctr r4
	li r9, 3
	mtctr r9
2:
	lwz r31, 0(r7)
	cmpw cr6, r6, r30
	cmpw cr0, r6, r12
	bdnz 2b
	cmplwi cr7, r10, 5378
	lfs f5, -4(r8)
	beq cr1, 3f
	cmpw cr1, r30, r3
3:
	bl f_callee
	cntlzw r12, r12
	rlwinm r10, r9, 20, 1, 7
	stfs f3, 8(r3)
	slwi r4, r11, 13
	rlwinm r30, r4, 0, 9, 27
	blr
k_end:
f_callee:
	blr
