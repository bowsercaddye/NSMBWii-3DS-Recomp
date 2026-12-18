	.text
	.globl k
k:
	rlwinm r31, r30, 29, 0, 17
	bl f_callee
	lfs f3, 8(r9)
	fcmpu cr7, f3, f4
	creqv 18, 24, 4
	fcmpu cr2, f2, f1
	li r9, 1
	mtctr r3
	li r9, 3
	mtctr r9
1:
	add. r9, r9, r30
	bdnz 1b
	cmpw cr2, r6, r5
	li r11, 2
	mtctr r12
	li r9, 3
	mtctr r9
2:
	lwz r9, 0(r3)
	bdnz 2b
	mcrxr cr7
	crand 0, 26, 29
	rlwinm. r6, r6, 11, 28, 29
	li r11, 3
	mtctr r9
	li r9, 3
	mtctr r9
3:
	cmpw cr7, r3, r10
	add. r12, r12, r9
	lwz r31, 0(r5)
	bdnz 3b
	addi r6, r3, 23656
	add. r8, r8, r7
	or. r10, r30, r11
	xori r6, r31, 60827
	fcmpo cr0, f1, f0
	cmpwi cr1, r11, 5323
	li r8, 2
	mtctr r9
	li r9, 3
	mtctr r9
4:
	lwz r3, 0(r5)
	add. r3, r6, r9
	bdnz 4b
	cmpwi cr0, r5, 1164
	neg r11, r5
	subf r10, r31, r10
	lfs f2, 0(r7)
	bl f_callee
	crorc 22, 6, 18
	cmpw cr6, r3, r5
	srawi r3, r10, 24
	ori r4, r4, 23925
	bl f_callee
	srwi r30, r5, 18
	add r12, r4, r6
	sth r30, -8(r12)
	stb r30, 12(r5)
	subf. r10, r4, r30
	bl f_callee
	crxor 24, 31, 31
	subf. r9, r12, r30
	add r12, r12, r10
	blr
k_end:
f_callee:
	blr
