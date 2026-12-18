	.text
	.globl k
k:
	sth r4, 12(r31)
	rlwinm r11, r9, 25, 19, 26
	lbz r6, 8(r7)
	subf r4, r9, r30
	beq cr0, 1f
	andi. r9, r30, 63029
	cntlzw. r30, r4
	mcrxr cr1
	crand 6, 31, 25
	crandc 29, 25, 26
	lfs f4, 0(r4)
	subf. r11, r11, r31
	rlwinm. r3, r7, 17, 11, 31
	srawi r12, r6, 25
	li r3, 2
	mtctr r9
	li r9, 3
	mtctr r9
2:
	add. r10, r31, r11
	bdnz 2b
	li r7, 3
	mtctr r5
	li r9, 3
	mtctr r9
3:
	add. r7, r3, r9
	bdnz 3b
	cmpwi cr1, r3, 1789
	srwi r5, r3, 5
1:
	mcrxr cr7
	lha r4, 16(r12)
	crand 10, 3, 10
	creqv 9, 3, 12
	and r4, r11, r12
	cror 27, 7, 15
	lfs f4, -4(r8)
	addi r10, r31, 11385
	mcrxr cr0
	lhz r11, -4(r30)
	blr
k_end:
f_callee:
	blr
