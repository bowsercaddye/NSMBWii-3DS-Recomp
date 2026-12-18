	.text
	.globl k
k:
	crandc 3, 30, 2
	crnor 29, 7, 16
	mcrf cr2, cr1
	addi r3, r4, -4656
	stb r30, 8(r8)
	crorc 31, 0, 20
	xor r31, r11, r5
	crnand 25, 6, 13
	rlwinm. r4, r11, 7, 25, 30
	mcrf cr1, cr1
	lfs f1, 0(r31)
	blr
k_end:
f_callee:
	blr
