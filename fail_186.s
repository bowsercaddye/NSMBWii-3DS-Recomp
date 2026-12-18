	.text
	.globl k
k:
	cmplw cr0, r31, r30
	ble cr6, 1f
	mcrxr cr7
	subf r11, r6, r10
1:
	sth r12, -12(r6)
	bl f_callee
	subf r3, r31, r30
	cmpw cr1, r12, r6
	stw r8, -16(r12)
	add. r3, r9, r30
	blr
k_end:
f_callee:
	blr
