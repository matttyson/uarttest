# Builds the guest programs with the Windows Server 2003 SP1 DDK (3790.1830) alone: its 16-bit compiler (bin\bin16)
# makes UARTTEST.EXE (Windows 3.1) and UARTID.EXE (DOS), its 32-bit one (bin\x86) makes UARTNT.EXE (Windows 2000).
#   Windows:  C:\WINDDK\3790.1830\bin\x86\nmake DDK=C:\WINDDK\3790.1830
#   Linux:    make (see GNUmakefile)

!IFNDEF DDK
!ERROR Set DDK to the folder of the DDK: nmake DDK=C:\WINDDK\3790.1830
!ENDIF

# The 16-bit compiler looks for its passes and messages in PATH
PATH = $(DDK)\bin\bin16;$(PATH)
CL16 = $(DDK)\bin\bin16\cl.exe /nologo /c /W3 /Os /X /I$(DDK)\inc\inc16
LINK16 = $(DDK)\bin\bin16\link.exe
LIB16 = $(DDK)\lib\lib16
CL32 = $(DDK)\bin\x86\cl.exe /nologo /c /W3 /O2 /MT /X /I$(DDK)\inc\w2k /I$(DDK)\inc\crt
LINK32 = $(DDK)\bin\x86\link.exe /nologo
LIBW2K = $(DDK)\lib\w2k\i386

all: UARTID.EXE UARTTEST.EXE UARTNT.EXE

# Keep the large model (/AL): the program passes far pointers to sscanf and vsprintf
UARTTEST.EXE: uarttest.c packet.h UARTTEST.DEF
	$(CL16) /AL /G2 /GA /FoUARTTEST.OBJ uarttest.c
	$(LINK16) @<<
/NOLOGO /NOD /NOE UARTTEST
UARTTEST.EXE
NUL
$(LIB16)\libw $(LIB16)\llibcew $(LIB16)\oldnames
UARTTEST.DEF
<<

# /G0: for the 8088
UARTID.EXE: uartid.c
	$(CL16) /AL /G0 /FoUARTID.OBJ uartid.c
	$(LINK16) @<<
/NOLOGO /NOD /NOE UARTID
UARTID.EXE
NUL
$(LIB16)\llibce $(LIB16)\oldnames
;
<<

UARTNT.EXE: uartnt.c packet.h
	$(CL32) /FoUARTNT.OBJ uartnt.c
	$(LINK32) /subsystem:console,4.0 /ignore:4078 /libpath:$(LIBW2K) /libpath:$(DDK)\lib\crt\i386 /out:UARTNT.EXE UARTNT.OBJ kernel32.lib bufferoverflowu.lib

clean:
	-del UARTTEST.OBJ UARTID.OBJ UARTNT.OBJ
