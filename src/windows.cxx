#ifdef _WIN32

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "windows.hxx"
#include "terminal.hxx"

#undef min
#undef max

namespace replxx {

static WORD ansi16_to_win_attr( uint8_t idx ) {
	WORD attr = 0;
	if ( idx & 1 ) attr |= FOREGROUND_RED;
	if ( idx & 2 ) attr |= FOREGROUND_GREEN;
	if ( idx & 4 ) attr |= FOREGROUND_BLUE;
	if ( idx & 8 ) attr |= FOREGROUND_INTENSITY;
	return attr;
}

static WORD rgb888_to_win_attr( uint8_t r, uint8_t g, uint8_t b ) {
	auto const range( std::minmax( { r, g, b } ) );
	int const low( range.first );
	int const high( range.second );
	int const delta( high - low );

	if ( high <= 64 ) {
		return 0;
	}

	// below 10% saturation
	if ( delta * 10 < high ) {
		// approximate the legacy console grayscale palette (0, 128, 192, 255)
		if ( high < 160 ) {
			return FOREGROUND_INTENSITY; // dark gray
		} else if ( high < 224 ) {
			return FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE; // light gray
		}
		return FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_INTENSITY; // white
	}

	int hue;
	if ( high == r ) {
		hue =   0 + 60 * ( static_cast<int>( g ) - b ) / delta;
	} else if ( high == g ) {
		hue = 120 + 60 * ( static_cast<int>( b ) - r ) / delta;
	} else {
		hue = 240 + 60 * ( static_cast<int>( r ) - g ) / delta;
	}
	if ( hue < 0 ) {
		hue += 360;
	}

	struct HueColor {
		int hue;
		WORD color;
	};
	static HueColor const colors[] = {
		{   0, FOREGROUND_RED },
		{  60, FOREGROUND_RED | FOREGROUND_GREEN },
		{ 120, FOREGROUND_GREEN },
		{ 180, FOREGROUND_GREEN | FOREGROUND_BLUE },
		{ 240, FOREGROUND_BLUE },
		{ 260, FOREGROUND_RED | FOREGROUND_BLUE }, // violet -> magenta
		{ 300, FOREGROUND_RED | FOREGROUND_BLUE }, // magenta
	};
	WORD color( 0 );
	int bestDistance( 360 );
	for ( HueColor const& candidate : colors ) {
		int distance( std::abs( hue - candidate.hue ) );
		distance = std::min( distance, 360 - distance );
		if ( distance < bestDistance ) {
			bestDistance = distance;
			color = candidate.color;
		}
	}
	return color | ( high >= 192 ? FOREGROUND_INTENSITY : 0 );
}

static WORD xterm256_to_win_attr( uint8_t idx ) {
	if ( idx < 16 ) {
		return ansi16_to_win_attr( idx );
	}

	uint8_t r, g, b;
	if ( idx < 232 ) {
		static uint8_t const cube[6] = { 0, 95, 135, 175, 215, 255 };
		int c = idx - 16;
		r = cube[c / 36];
		g = cube[( c / 6 ) % 6];
		b = cube[c % 6];
	} else {
		r = g = b = 8 + ( idx - 232 ) * 10;
	}

	return rgb888_to_win_attr( r, g, b );
}

WORD const WinAttributes::FG = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_INTENSITY;
WORD const WinAttributes::BG = BACKGROUND_RED | BACKGROUND_GREEN | BACKGROUND_BLUE | BACKGROUND_INTENSITY;

void WinAttributes::set_fg( WORD fg ) {
	_consoleAttr = ( _consoleAttr & ~FG ) | ( fg & FG );
}

void WinAttributes::set_bg( WORD bg ) {
	_consoleAttr = ( _consoleAttr & ~BG ) | ( bg & BG );
}

void WinAttributes::apply_basic_sgr( uint8_t code ) {
	if ( code == 0 ) { // RESET
		_consoleAttr = _defaultAttr;
		_bold = false;
	} else if ( code == 1 ) { // BOLD
		_bold = true;
	} else if ( code == 22 ) { // NO BOLD
		_bold = false;
	} else if ( code == 39 ) { // foreground default
		set_fg( _defaultAttr );
	} else if ( code == 49 ) { // background default
		set_bg( _defaultAttr );
	} else if ( ( code >= 30 ) && ( code <= 37 ) ) { // foreground
		set_fg( ansi16_to_win_attr( code - 30 ) );
	} else if ( ( code >= 90 ) && ( code <= 97 ) ) { // foreground bright
		set_fg( ansi16_to_win_attr( code - 90 + 8 ) );
	} else if ( ( code >= 40 ) && ( code <= 47 ) ) { // background
		set_bg( ansi16_to_win_attr( code - 40 ) << 4 );
	} else if ( ( code >= 100 ) && ( code <= 107 ) ) { // background bright
		set_bg( ansi16_to_win_attr( code - 100 + 8 ) << 4 );
	}
}

bool WinAttributes::apply_sgr( char const* p, char const* final ) {
	auto read_param = [&p, final]( uint8_t& param ) {
		if ( ( p >= final ) || ( *p == ';' ) ) {
			return false;
		}
		uint32_t value( 0 );
		for ( ; ( p < final ) && ( *p != ';' ); ++ p ) {
			if ( ( *p < '0' ) || ( *p > '9' ) ) {
				return false;
			}
			value = value * 10 + ( *p - '0' );
			if ( value > 255 ) {
				return false;
			}
		}
		param = static_cast<uint8_t>( value );
		++ p; // skip the separator or final 'm'
		return true;
	};

	while ( p <= final ) {
		if ( ( p == final ) || ( *p == ';' ) ) { // empty param -> reset
			apply_basic_sgr( 0 );
			++ p;
			continue;
		}
		uint8_t code;
		if ( ! read_param( code ) ) {
			return false;
		}
		if ( ( code != 38 ) && ( code != 48 ) ) {
			apply_basic_sgr( code );
			continue;
		}

		// extended color sequence
		uint8_t mode;
		if ( ! read_param( mode ) ) {
			return false;
		}
		WORD color;
		if ( mode == 5 ) {
			uint8_t index;
			if ( ! read_param( index ) ) {
				return false;
			}
			color = xterm256_to_win_attr( index );
		} else if ( mode == 2 ) {
			uint8_t r, g, b;
			if ( ! read_param( r ) || ! read_param( g ) || ! read_param( b ) ) {
				return false;
			}
			color = rgb888_to_win_attr( r, g, b );
		} else {
			return false;
		}
		if ( code == 38 ) {
			set_fg( color );
		} else {
			set_bg( color << 4 );
		}
	}
	return true;
}

static bool read_csi_params( char const* p, char const* final, int* params, int maxParams ) {
	for ( int count( 0 ); ; ++ p ) {
		if ( count == maxParams ) {
			return false;
		}
		int value( 0 );
		for ( ; ( p < final ) && ( *p != ';' ); ++ p ) {
			if ( ( *p < '0' ) || ( *p > '9' ) ) {
				return false;
			}
			value = value * 10 + ( *p - '0' );
			if ( value > 65535 ) {
				return false;
			}
		}
		params[count++] = value;
		if ( p == final ) {
			return true;
		}
	}
}

static bool handle_cursor_position( HANDLE out_, char finalByte, int const* params ) {
	CONSOLE_SCREEN_BUFFER_INFO info;
	if ( ! GetConsoleScreenBufferInfo( out_, &info ) ) {
		return false;
	}
	int const n( std::max( params[0], 1 ) );
	int const top( info.srWindow.Top );
	int const bottom( info.srWindow.Bottom );
	int const left( info.srWindow.Left );
	int const right( info.srWindow.Right );
	int row( info.dwCursorPosition.Y );
	int col( info.dwCursorPosition.X );
	switch ( finalByte ) {
		case 'A': row = std::max( top, row - n ); break; // cursor up
		case 'B': row = std::min( bottom, row + n ); break; // cursor down
		case 'C': col = std::min( right, col + n ); break; // cursor forward (right)
		case 'D': col = std::max( left, col - n ); break; // cursor backward (left)
		case 'E': row = std::min( bottom, row + n ); col = left; break; // cursor down and move to beginning of line
		case 'F': row = std::max( top, row - n ); col = left; break; // cursor up and move to beginning of line
		case 'G': col = std::min( right, left + n - 1 ); break; // move cursor to column n (1-based)
		case 'H':
		case 'f': // move cursor to specified row and column (1-based)
			int const x( std::max( params[1], 1 ) );
			row = std::min( bottom, top + n - 1 );
			col = std::min( right, left + x - 1 );
			break;
	}
	COORD const pos = { static_cast<SHORT>( col ), static_cast<SHORT>( row ) };
	return SetConsoleCursorPosition( out_, pos );
}

static bool handle_erase( HANDLE out_, char finalByte, int mode ) {
	CONSOLE_SCREEN_BUFFER_INFO info;
	if ( ! GetConsoleScreenBufferInfo( out_, &info ) ) {
		return false;
	}
	// assume the window spans the full buffer width
	int const width( info.dwSize.X );
	int const cursor( info.dwCursorPosition.Y * width + info.dwCursorPosition.X );
	int first, last;
	if ( finalByte == 'J' ) { // erase in display
		first = info.srWindow.Top * width;
		last = ( info.srWindow.Bottom + 1 ) * width - 1;
	} else { // erase in line
		first = info.dwCursorPosition.Y * width;
		last = first + width - 1;
	}
	if ( mode == 0 ) { // 0: erase from cursor to end
		first = std::max( first, cursor );
	} else if ( mode == 1 ) { // 1: erase from start to cursor
		last = std::min( last, cursor );
	} // 2: erase all
	if ( first > last ) {
		return true;
	}
	COORD const start = { static_cast<SHORT>( first % width ), static_cast<SHORT>( first / width ) };
	DWORD const len( static_cast<DWORD>( last - first + 1 ) );
	DWORD written( 0 );
	return FillConsoleOutputCharacterA( out_, ' ', len, start, &written )
		&& FillConsoleOutputAttribute( out_, info.wAttributes, len, start, &written );
}

static char const* HandleEsc( HANDLE out_, char const* p, char const* end ) {
	if ( p == end ) {
		return end;
	}
	if ( *p != '[' ) {
		return p + 1;
	}
	// CSI

	char const* seqStart( p + 1 );
	char const* seqFinal( seqStart );
	for ( ; seqFinal < end; ++ seqFinal ) {
		char c( *seqFinal );
		if ( ( c >= 0x40 ) && ( c <= 0x7E ) ) {
			break;
		}
	}

	if ( seqFinal == end ) {
		return end;
	}

	char const finalByte( *seqFinal );
	if ( finalByte == 'm' ) {
		// preserve default console attributes for reset
		static HANDLE console( INVALID_HANDLE_VALUE );
		static WinAttributes current;
		if ( console != out_ ) {
			CONSOLE_SCREEN_BUFFER_INFO info;
			if ( ! GetConsoleScreenBufferInfo( out_, &info ) ) {
				return nullptr;
			}
			current = { info.wAttributes, info.wAttributes, false };
			console = out_;
		}

		WinAttributes next( current );
		if ( ! next.apply_sgr( seqStart, seqFinal ) ) {
			// skip malformed sequence
			return seqFinal + 1;
		}
		WORD value( next._consoleAttr | ( next._bold ? FOREGROUND_INTENSITY : 0 ) );
		if ( ! SetConsoleTextAttribute( out_, value ) ) {
			return nullptr;
		}
		current = next;
	} else if ( strchr( "ABCDEFGHf", finalByte ) ) {
		int params[2] = { 0, 0 };
		int const maxParams( ( finalByte == 'H' ) || ( finalByte == 'f' ) ? 2 : 1 );
		if ( ! read_csi_params( seqStart, seqFinal, params, maxParams ) ) {
			// skip malformed sequence
			return seqFinal + 1;
		}
		if ( ! handle_cursor_position( out_, finalByte, params ) ) {
			return nullptr;
		}
	} else if ( ( finalByte == 'J' ) || ( finalByte == 'K' ) ) {
		int mode( 0 );
		if ( ! read_csi_params( seqStart, seqFinal, &mode, 1 ) || ( mode > 2 ) ) {
			// skip malformed sequence
			return seqFinal + 1;
		}
		if ( ! handle_erase( out_, finalByte, mode ) ) {
			return nullptr;
		}
	} else if ( ( finalByte == 'h' ) || ( finalByte == 'l' ) ) {
		if ( seqFinal - seqStart == 3 && memcmp( seqStart, "?25", 3 ) == 0 ) {
			// handle cursor visibility
			CONSOLE_CURSOR_INFO cursorInfo;
			if ( ! GetConsoleCursorInfo( out_, &cursorInfo ) ) {
				return nullptr;
			}
			cursorInfo.bVisible = finalByte == 'h';
			if ( ! SetConsoleCursorInfo( out_, &cursorInfo ) ) {
				return nullptr;
			}
		}
	}
	// otherwise skip unsupported escape sequence

	return seqFinal + 1;
}

int win_write( HANDLE out_, bool autoEscape_, char const* str_, int size_ ) {
	int count( 0 );
	if ( tty::out ) {
		DWORD nWritten( 0 );
		if ( autoEscape_ ) {
			WriteConsoleA( out_, str_, size_, &nWritten, nullptr );
			count = nWritten;
		} else {
			char const* s( str_ );
			char const* e( str_ + size_ );
			while ( str_ < e ) {
				if ( *str_ == 27 ) {
					if ( s < str_ ) {
						int toWrite( static_cast<int>( str_ - s ) );
						WriteConsoleA( out_, s, static_cast<DWORD>( toWrite ), &nWritten, nullptr );
						count += nWritten;
						if ( static_cast<int>( nWritten ) != toWrite ) {
							return count;
						}
					}
					s = HandleEsc( out_, str_ + 1, e );
					if ( ! s ) {
						return -1;
					}
					int escaped( static_cast<int>( s - str_ ) );
					count += escaped;
					str_ = s;
				} else {
					++ str_;
				}
			}

			if ( s < str_ ) {
				WriteConsoleA( out_, s, static_cast<DWORD>( str_ - s ), &nWritten, nullptr );
				count += nWritten;
			}
		}
	} else {
		count = _write( 1, str_, size_ );
	}
	return ( count );
}

}

#endif

