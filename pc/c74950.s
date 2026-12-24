== 00c74950 
c74950 push -1
c74952 push 19830f0
c74957 mov eax, fs:[0]
c7495d push eax
c7495e sub esp, 1c
c74961 push ebx
c74962 push ebp
c74963 push esi
c74964 push edi
c74965 mov eax, [1f78aa0]
c7496a xor eax, esp
c7496c push eax
c7496d lea eax, [esp + 30]
c74971 mov fs:[0], eax
c74977 mov ebp, ecx
c74979 test byte ptr [ebp + 5c], 4
c7497d jne c7498c
c7497f test byte ptr [ebp + 2ac], 4
c74986 je c74b02
