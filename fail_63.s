	.text
	.globl k
k:
	or. r3, r12, r10
	bge cr1, 1f
	li r8, 2
	mtctr r30
	li r9, 3
	mtctr r9
2:
	lwz r5, 0(r31)
	cmpw cr2, r11, r3
	cmpw cr1, r9, r7
	bdnz 2b
	ble cr1, 3f
	cmpw cr0, r11, r10
	cmpwi cr0, r6, 12167
	mcrf cr1, cr6
	li r11, 2
	mtctr r31
	li r9, 3
	mtctr r9
4:
	cmpw cr1, r10, r30
	stw r31, 4(r7)
	bdnz 4b
	crorc 12, 1, 12
	cmplwi cr1, r3, 3120
	add r9, r10, r11
3:
	li r11, 1
	mtctr r10
	li r9, 3
	mtctr r9
5:
	stw r3, 4(r4)
	stw r8, 4(r7)
	add. r3, r6, r6
	bdnz 5b
	mcrxr cr0
	lfs f7, 0(r11)
	subf. r31, r10, r10
	creqv 31, 9, 16
1:
	sth r6, -12(r10)
	mcrf cr1, cr1
	xori r4, r8, 46007
	subf. r4, r10, r5
	blr
k_end:
f_callee:
	blr
