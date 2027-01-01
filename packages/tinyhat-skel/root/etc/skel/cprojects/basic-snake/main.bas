#include "fbgfx.bi"
#include "sound.bi"

Const W = 32, H = 18, CELL = 10, TOP = 15

Type Part
	x As Integer
	y As Integer
End Type

Dim Shared snake(0 To W * H) As Part
Dim Shared As Integer length, hatx, haty, score

Sub Block(x As Integer, y As Integer, c As Integer)
	Line (x * CELL + 1, TOP + y * CELL + 1)-Step(CELL - 2, CELL - 2), c, BF
End Sub

Sub DrawHat()
	Dim As Integer x = hatx * CELL, y = TOP + haty * CELL
	Line (x + 3, y + 1)-Step(4, 6), 4, BF
	Line (x + 3, y + 5)-Step(4, 0), 12
	Line (x + 1, y + 8)-Step(8, 0), 4
End Sub

Sub NewHat()
	Dim taken As Integer
	Do
		hatx = Int(Rnd * W)
		haty = Int(Rnd * H)
		taken = 0
		For i As Integer = 0 To length - 1
			If snake(i).x = hatx And snake(i).y = haty Then taken = 1
		Next
	Loop While taken
	DrawHat
End Sub

Sub ShowScore()
	Line (0, 0)-(319, TOP - 2), 0, BF
	Draw String (8, 3), "Hats: " & score, 15
End Sub

Function PlayRound() As Integer
	Dim As Integer dx = 1, dy = 0
	Dim k As String

	Cls
	Line (0, TOP - 1)-(319, TOP - 1), 8
	length = 4
	score = 0
	For i As Integer = 0 To length - 1
		snake(i).x = W \ 2 - i
		snake(i).y = H \ 2
		Block snake(i).x, snake(i).y, 3
	Next
	NewHat
	ShowScore
	Draw String (176, 3), "Press an arrow key", 7
	Sleep
	ShowScore

	Do
		Sleep IIf(score < 30, 130 - score * 2, 70), 1

		Do
			k = Inkey
			Select Case k
			Case Chr(255) + "H": If dy = 0 Then dx = 0: dy = -1: Exit Do
			Case Chr(255) + "P": If dy = 0 Then dx = 0: dy = 1: Exit Do
			Case Chr(255) + "K": If dx = 0 Then dx = -1: dy = 0: Exit Do
			Case Chr(255) + "M": If dx = 0 Then dx = 1: dy = 0: Exit Do
			Case Chr(27), Chr(255) + "k": Return 0
			End Select
		Loop While Len(k)

		Dim As Part head = Type(snake(0).x + dx, snake(0).y + dy)
		Dim As Part tail = snake(length - 1)
		If head.x < 0 Or head.x >= W Or head.y < 0 Or head.y >= H Then Exit Do
		For i As Integer = 0 To length - 2
			If snake(i).x = head.x And snake(i).y = head.y Then Exit Do
		Next

		For i As Integer = length To 1 Step -1
			snake(i) = snake(i - 1)
		Next
		snake(0) = head
		Block head.x, head.y, 3

		If head.x = hatx And head.y = haty Then
			length += 1
			score += 1
			ShowScore
			Play "mb t255 l32 o3 c g"
			NewHat
		Else
			Block tail.x, tail.y, 0
		End If
	Loop

	Play "mb t200 l16 o2 g e c"
	Return 1
End Function

Randomize
ScreenRes 320, 200, 8
WindowTitle "Hat Snake"
SetMouse , , 0

Do While PlayRound()
	Color 15
	Locate 12, 11: Print " Enter to play again "
	Locate 14, 11: Print "     Esc to quit     "
	Dim k As String
	Do
		k = Inkey
		Sleep 10, 1
	Loop Until k = Chr(13) Or k = Chr(27) Or k = Chr(255) + "k"
	If k <> Chr(13) Then Exit Do
Loop
