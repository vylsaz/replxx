#ifndef REPLXX_WINDOWS_HXX_INCLUDED
#define REPLXX_WINDOWS_HXX_INCLUDED 1

#include <conio.h>
#include <windows.h>
#include <io.h>
#include <stdint.h>

namespace replxx {

struct WinAttributes {
public:
	WORD _defaultAttr;
	WORD _consoleAttr;
	bool _bold;

	bool apply_sgr( char const* p, char const* final );
private:
	static WORD const FG;
	static WORD const BG;

	void apply_basic_sgr( uint8_t code );
	void set_fg( WORD fg );
	void set_bg( WORD bg );
};

int win_write( HANDLE, bool, char const*, int );

}

#endif
