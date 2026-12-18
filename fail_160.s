	.text
	.globl k
k:
	bl f_callee
	bl f_callee
	mcrf cr7, cr1
	lha r9, -16(r10)
	mcrf cr6, cr2
	bl f_callee
	mcrf cr2, cr1
	fcmpu cr2, f4, f6
	add r31, r30, r8
	lbz r4, 8(r10)
	stw r4, -12(r11)
	fcmpo cr1, f3, f0
	crand 19, 30, 31
	creqv 28, 22, 10
	crnand 6, 7, 23
	blr
k_end:
f_callee:
	blr
