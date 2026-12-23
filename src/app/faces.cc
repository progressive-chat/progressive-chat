// SPDX-License-Identifier: AGPL-3.0-only
// pchat.app.faces -- Embedded SIL OFL 1.1 Open Sans fonts (#embed) so desktop,
// Android, iOS, and Web render identical typography without external font paths.
export module pchat.app.faces;

export namespace pchat::app {

struct faces {
  static constexpr unsigned char regular[] = {
#embed "../../fonts/OpenSans-Regular.ttf"
  };
  static constexpr unsigned char semibold[] = {
#embed "../../fonts/OpenSans-SemiBold.ttf"
  };
};

}  // namespace pchat::app
