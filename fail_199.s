	.text
	.globl k
k:
	beq cr7, 1f
	mcrxr cr7
	bgt cr7, 2f
	neg r4, r31
	mcrf cr6, cr6
2:
	stfs f5, 4(r5)
	fadds. f2, f4, f2
	fcmpu cr7, f7, f2
	extsh. r8, r4
	lfs f5, -8(r11)
	stfs f3, 4(r8)
	li r4, 2
	mtctr r5
	li r9, 3
	mtctr r9
3:
	cmpw cr0, r3, r11
	stw r7, 4(r3)
	bdnz 3b
1:
	and. r30, r30, r11
	subf r5, r5, r11
	stfs f1, 8(r3)
	cmpw cr2, r9, r8
	lfs f6, -4(r11)
	stfs f4, -4(r6)
	fcmpu cr6, f6, f1
	extsb. r10, r9
	addi r9, r3, -5700
	mcrxr cr2
	xori r3, r5, 62539
	mcrf cr6, cr2
	bl f_callee
	cmplw cr7, r9, r4
	subf. r30, r3, r5
	addi r6, r12, 25363
	cmplwi cr6, r7, 5569
	lwz r5, 8(r8)
	stw r5, -12(r3)
	blr
k_end:
f_callee:
	blr
