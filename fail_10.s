	.text
	.globl k
k:
	crnand 15, 9, 24
	mcrf cr1, cr0
	stw r11, -16(r10)
	crxor 20, 28, 22
	andi. r7, r12, 38492
	rlwinm r7, r9, 22, 0, 10
	srawi r4, r9, 10
	crand 22, 3, 2
	mcrf cr2, cr0
	rlwinm. r31, r30, 9, 20, 25
	stw r4, -8(r7)
	cmplw cr0, r31, r30
	mtcrf 160, r9
	extsb r10, r12
	sth r10, 12(r3)
	neg r9, r9
	crorc 9, 28, 1
	lwz r7, -8(r9)
	lfs f1, 8(r11)
	add r30, r12, r7
	blr
k_end:
f_callee:
	blr
