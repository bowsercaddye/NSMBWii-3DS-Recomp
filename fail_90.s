	.text
	.globl k
k:
	xori r12, r11, 29598
	mcrxr cr6
	ble cr0, 1f
	cmpwi cr1, r5, 10810
	bl f_callee
	cror 27, 31, 12
	rlwinm r11, r30, 22, 6, 9
	mcrf cr2, cr1
	extsh r7, r31
	bl f_callee
	rlwinm. r6, r30, 2, 4, 11
	extsh. r4, r5
	li r9, 2
	mtctr r3
	li r9, 3
	mtctr r9
2:
	lwz r11, 0(r11)
	cmpw cr0, r3, r8
	cmpw cr2, r6, r3
	bdnz 2b
	fcmpo cr1, f3, f0
	crnor 13, 18, 10
	mcrxr cr6
	addi r31, r30, 3853
	mcrf cr6, cr0
	slwi r6, r7, 30
	ori r8, r12, 42872
1:
	mcrxr cr6
	mcrxr cr6
	bl f_callee
	fsubs. f1, f1, f3
	add. r9, r31, r7
	crand 27, 24, 31
	cmpw cr1, r10, r7
	mcrf cr0, cr1
	ble cr7, 3f
3:
	bl f_callee
	lbz r8, 0(r3)
	blr
k_end:
f_callee:
	blr
