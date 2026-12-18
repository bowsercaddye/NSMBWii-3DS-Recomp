	.text
	.globl k
k:
	cmpw cr1, r5, r5
	sth r5, 8(r5)
	mcrf cr0, cr6
	extsb. r7, r12
	stfs f0, 4(r11)
	bgt cr7, 1f
	or. r9, r5, r30
	and. r10, r7, r10
	sth r5, -12(r7)
	bgt cr1, 2f
	lbz r3, -12(r31)
	li r4, 2
	mtctr r31
	li r9, 3
	mtctr r9
3:
	add. r5, r10, r5
	cmpw cr7, r30, r5
	bdnz 3b
	addi r10, r5, -19081
	fcmpo cr1, f4, f0
	fcmpu cr0, f3, f5
	lhz r31, -12(r9)
	lfs f1, 0(r30)
	crandc 27, 21, 19
2:
	cmplw cr1, r8, r12
	li r11, 3
	mtctr r9
	li r9, 3
	mtctr r9
4:
	lwz r5, 0(r31)
	stw r9, 4(r11)
	bdnz 4b
	stfs f6, -4(r6)
	srwi r30, r11, 5
	bgt cr2, 5f
	add. r11, r10, r7
	slwi r10, r31, 19
	subf. r11, r5, r10
	stb r5, 0(r3)
	cror 21, 30, 9
1:
	lfs f7, 4(r9)
	sth r6, 4(r6)
	addi r11, r3, 25841
	stfs f6, 8(r4)
	ori r6, r30, 48897
5:
	crxor 11, 20, 30
	blr
k_end:
f_callee:
	blr
