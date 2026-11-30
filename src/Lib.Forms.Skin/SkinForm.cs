// <eddie_source_header>
// This file is part of Eddie/AirVPN software.
// Copyright (C)2014-2026 AirVPN (support@airvpn.org) / https://airvpn.org
//
// Eddie is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
// 
// Eddie is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
// 
// You should have received a copy of the GNU General Public License
// along with Eddie. If not, see <http://www.gnu.org/licenses/>.
// </eddie_source_header>

using System;
using System.Drawing;
using System.Globalization;
using System.Windows.Forms;

#pragma warning disable CA1416 // Windows only

namespace Eddie.Forms.Skin
{
	public class SkinForm : Form
	{
		public static string InternalName = "Eddie";

		public static SkinReference Skin = new SkinReference();

		public bool MinimizeInTray = false;

		private bool m_layoutKeepSaved = false; // saved layout not applied as is at startup: written back at exit unless the window was moved or resized
		private Rectangle m_layoutSavedBounds;
		private Rectangle m_layoutAppliedBounds;

		public SkinForm()
		{
			if (SkinUtilsCore.IsUnix())
			{
				MinimumSize = new Size(160, 100); // explicit positive minimum: without it Mono publishes a negative WM_NORMAL_HINTS min height
				this.HandleCreated += (sender, ex) => Mono.XWindowManagers.SetWmClass(InternalName, InternalName, this.Handle);
			}
		}

		public void CommonInit(string Title)
		{
			if (Title != "")
			{
				Text = InternalName + " - " + Title;
			}

			Icon = global::Eddie.Forms.Skin.Properties.Resources.icon; // Note: VS2022 suggest a wrong semplification

			SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw | ControlStyles.UserPaint, true);

		}

		public virtual void OnPreInitializeComponent()
		{
			/*
            AutoScaleMode = AutoScaleMode.Font;
            AutoScaleDimensions = new SizeF(6F, 13F);
            */
		}

		public virtual void OnInitializeComponent()
		{
			ApplySkin();
		}

		protected override void OnLoad(EventArgs e)
		{
			base.OnLoad(e);
		}

		protected override void OnPaintBackground(PaintEventArgs e)
		{
			if (this.BackgroundImage != null)
				base.OnPaintBackground(e);
			else
			{
				e.Graphics.FillRectangle(Skin.GetBrush("color.form.background"), ClientRectangle);
				DrawImageOpt(e.Graphics, SkinUtils.GetSkinResourceImage("form"), ClientRectangle);

				//base.OnPaintBackground(e);
			}
		}

		public void ApplySkin()
		{
			if (DesignMode == false)
				OnApplySkin();
		}

		public virtual void OnApplySkin()
		{
			Skin.Apply(this);
		}

		public string GetFormLayout()
		{
			string output = "";
			if (this.Visible)
				output += "1,";
			else
				output += "0,";

			if (this.WindowState == FormWindowState.Minimized)
				output += "m,";
			else if (this.WindowState == FormWindowState.Maximized)
				output += "M,";
			else
				output += "n,";

			Rectangle R = this.Bounds;
			if (this.WindowState != FormWindowState.Normal)
				R = this.RestoreBounds;

			// Saved layout not applied as is at startup (moved on screen or resized): written back unless the window was moved or resized.
			if (m_layoutKeepSaved)
			{
				if (R == m_layoutAppliedBounds)
					R = m_layoutSavedBounds;
				else
					m_layoutKeepSaved = false;
			}

			output += R.X.ToString(CultureInfo.InvariantCulture) + ",";
			output += R.Y.ToString(CultureInfo.InvariantCulture) + ",";
			/*
			output += Convert.ToString(ClientSize.Width) + ",";
			output += Convert.ToString(ClientSize.Height);
            */
			// 2.11.4
			output += R.Width.ToString(CultureInfo.InvariantCulture) + ",";
			output += R.Height.ToString(CultureInfo.InvariantCulture);

			return output;
		}

		// Parses "visible,state,x,y,width,height" as written by GetFormLayout (invariant culture; versions up to
		// 2.27.2 wrote the numbers in the current culture). False when malformed or out of range.
		private static bool ParseFormLayout(string v, out string state, out Rectangle bounds)
		{
			state = "n";
			bounds = Rectangle.Empty;

			string[] fields = v.Split(',');
			if (fields.Length != 6)
				return false;

			int[] values = new int[4];
			for (int i = 0; i < 4; i++)
			{
				if ((int.TryParse(fields[i + 2], NumberStyles.Integer, CultureInfo.InvariantCulture, out values[i]) == false) &&
					(int.TryParse(fields[i + 2], NumberStyles.Integer, CultureInfo.CurrentCulture, out values[i]) == false))
					return false;
				if ((values[i] < -100000) || (values[i] > 100000))
					return false;
			}

			if ((fields[1] == "m") || (fields[1] == "M"))
				state = fields[1];
			bounds = new Rectangle(values[0], values[1], values[2], values[3]);
			return true;
		}

		// Window bounds for a saved layout: size at least minimumSize, inside the bounding rectangle of all monitors
		// (desk, which can start left of or above the primary screen), and the title bar on the working area of a
		// screen; otherwise centered on the primary screen working area, size reduced to fit.
		private static Rectangle GetFormLayoutBounds(Rectangle saved, Size minimumSize, Rectangle desk, Rectangle[] screenAreas, Rectangle primaryArea)
		{
			int l = saved.X;
			int t = saved.Y;
			int w = Math.Max(saved.Width, Math.Max(50, minimumSize.Width));
			int h = Math.Max(saved.Height, Math.Max(50, minimumSize.Height));

			if ((desk.Width > 0) && (desk.Height > 0))
			{
				w = Math.Min(w, desk.Width);
				h = Math.Min(h, desk.Height);
				if (l + w > desk.Right)
					l = desk.Right - w;
				if (l < desk.Left)
					l = desk.Left;
				if (t + h > desk.Bottom)
					t = desk.Bottom - h;
				if (t < desk.Top)
					t = desk.Top;
			}

			// At least half of the title bar height on one screen: a title bar split between two
			// adjacent screens always passes.
			int titleHeight = Math.Min(h, 30);
			Rectangle titleBar = new Rectangle(l, t, w, titleHeight);
			bool onScreen = false;
			foreach (Rectangle area in screenAreas)
			{
				Rectangle part = Rectangle.Intersect(area, titleBar);
				if ((part.Width >= Math.Min(100, w)) && (part.Height >= titleHeight / 2))
				{
					onScreen = true;
					break;
				}
			}
			if (onScreen == false)
			{
				w = Math.Min(w, primaryArea.Width);
				h = Math.Min(h, primaryArea.Height);
				l = primaryArea.Left + (primaryArea.Width - w) / 2;
				t = primaryArea.Top + (primaryArea.Height - h) / 2;
			}

			return new Rectangle(l, t, w, h);
		}

		private static Rectangle GetScreenArea(Screen screen)
		{
			// Working area, or the screen bounds when the platform reports an empty working area.
			Rectangle area = screen.WorkingArea;
			if ((area.Width <= 0) || (area.Height <= 0))
				area = screen.Bounds;
			return area;
		}

		public void SetFormLayout(string v, bool forceMinimized, bool forceMaximized, Size defaultSize)
		{
			Rectangle primaryArea = GetScreenArea(Screen.PrimaryScreen);

			// First run or malformed value: default size centered on the primary screen working area.
			string state = "n";
			Rectangle saved = Rectangle.Empty;
			bool haveSaved = ((v != "") && ParseFormLayout(v, out state, out saved));
			if (haveSaved == false)
			{
				state = "n";
				saved = new Rectangle(primaryArea.Left + (primaryArea.Width - defaultSize.Width) / 2, primaryArea.Top + (primaryArea.Height - defaultSize.Height) / 2, defaultSize.Width, defaultSize.Height);
			}

			Screen[] screens = Screen.AllScreens;
			Rectangle[] screenAreas = new Rectangle[screens.Length];
			for (int i = 0; i < screens.Length; i++)
				screenAreas[i] = GetScreenArea(screens[i]);

			Rectangle bounds = GetFormLayoutBounds(saved, MinimumSize, SystemInformation.VirtualScreen, screenAreas, primaryArea);

			this.StartPosition = FormStartPosition.Manual;

			if (this.WindowState == FormWindowState.Minimized)
			{
				// If started minimized (Windows shortcut 'run' mode), settings .Bounds below don't work if not visible.
				this.Visible = true;
			}

			this.Bounds = bounds;

			// A saved position or size that cannot be applied as is (display setup changed, monitor asleep) stays
			// in the profile until the user moves or resizes the window.
			m_layoutKeepSaved = (haveSaved && (bounds != saved));
			m_layoutSavedBounds = saved;
			m_layoutAppliedBounds = (this.WindowState == FormWindowState.Normal) ? this.Bounds : this.RestoreBounds;

			if (forceMinimized)
				state = "m";
			else if (forceMaximized)
				state = "M";

			if (state == "m")
			{
				if (MinimizeInTray)
				{
					Visible = false;
				}
				else
				{
					WindowState = FormWindowState.Minimized;
					Visible = true;
				}
			}

			else if (state == "M")
			{
				WindowState = FormWindowState.Maximized;
				Visible = true;
			}
			else if (state == "n")
			{
				WindowState = FormWindowState.Normal;
				Visible = true;
			}
		}

		public void SetClientSize(int w, int h)
		{
			//this.SetClientSizeCore(w, h);            
			ClientSize = new Size(w, h);
		}

		public void DrawString(Graphics G, string Text, Font Font, Brush Brush, PointF Point)
		{
			G.TextRenderingHint = System.Drawing.Text.TextRenderingHint.AntiAlias;

			int Delta = Convert.ToInt32(Font.Size / 7);
			Delta = 1;
			G.DrawString(Text, Font, Brushes.White, new PointF(Point.X - Delta, Point.Y - Delta));
			G.DrawString(Text, Font, Brushes.White, new PointF(Point.X + Delta, Point.Y + Delta));
			G.DrawString(Text, Font, Brushes.White, new PointF(Point.X - Delta, Point.Y + Delta));
			G.DrawString(Text, Font, Brushes.White, new PointF(Point.X + Delta, Point.Y - Delta));
			G.DrawString(Text, Font, Brush, Point);
		}

		public void DrawString(Graphics G, string Text, Font Font, Brush Brush, RectangleF Rect, StringFormat Format)
		{
			G.TextRenderingHint = System.Drawing.Text.TextRenderingHint.AntiAlias;

			int Delta = Convert.ToInt32(Font.Size / 7);
			Delta = 1;
			RectangleF RD1 = Rect;
			RectangleF RD2 = Rect;
			RectangleF RD3 = Rect;
			RectangleF RD4 = Rect;
			RD1.Offset(-Delta, -Delta);
			RD2.Offset(Delta, Delta);
			RD3.Offset(Delta, -Delta);
			RD4.Offset(-Delta, Delta);
			G.DrawString(Text, Font, Brushes.White, RD1, Format);
			G.DrawString(Text, Font, Brushes.White, RD2, Format);
			G.DrawString(Text, Font, Brushes.White, RD3, Format);
			G.DrawString(Text, Font, Brushes.White, RD4, Format);
			G.DrawString(Text, Font, Brush, Rect, Format);
		}

		public static void DrawImage(Graphics g, Image i, Rectangle r)
		{
			g.DrawImage(i, r);
		}

		public static void DrawImageOpt(Graphics g, Image i, Rectangle r)
		{
			g.DrawImage(i, r);
		}

		private static Size ExpandToBound(Size image, Size boundingBox)
		{
			double widthScale = 0, heightScale = 0;
			if (image.Width != 0)
				widthScale = (double)boundingBox.Width / (double)image.Width;
			if (image.Height != 0)
				heightScale = (double)boundingBox.Height / (double)image.Height;

			double scale = Math.Min(widthScale, heightScale);

			Size result = new Size((int)(image.Width * scale),
								(int)(image.Height * scale));
			return result;
		}

		public static void DrawImageContain(Graphics g, Image i, Rectangle r, int inflatePerc)
		{
			DrawImageContain(g, i, r, inflatePerc, Rectangle.Empty);
		}

		public static void DrawImageContain(Graphics g, Image i, Rectangle r, int inflatePerc, Rectangle rSource)
		{
			if (rSource.IsEmpty == false)
			{
				// Check/Normalize, otherwise Mono crash
				if ((rSource.Width == 0) || (rSource.Height == 0))
					return;
				if (rSource.Width > i.Width)
					rSource.Width = i.Width;
				if (rSource.Height > i.Height)
					rSource.Height = i.Height;
			}



			int idx = r.Width * inflatePerc / 100;
			int idy = r.Height * inflatePerc / 100;
			Rectangle rdi = new Rectangle(r.Left + idx / 2, r.Top + idy / 2, r.Width - idx, r.Height - idy);

			Size sizeImageBound = ExpandToBound(i.Size, rdi.Size);

			//if (sizeImageBound.Width < 20) sizeImageBound.Width = 16;
			//if (sizeImageBound.Height < 20) sizeImageBound.Height = 16;

			Rectangle rd = new Rectangle(
				(r.Left + r.Right) / 2 - sizeImageBound.Width / 2,
				(r.Top + r.Bottom) / 2 - sizeImageBound.Height / 2,
				sizeImageBound.Width,
				sizeImageBound.Height);

			if (rSource.IsEmpty)
				g.DrawImage(i, rd);
			else
			{
				Rectangle rd2 = rd;
				rd2.Width = rSource.Width * rd.Width / i.Width;
				g.DrawImage(i, rd2, rSource, GraphicsUnit.Pixel);
			}
		}

		public static void DrawStringOutline(Graphics g, String t, Font f, Brush b, Rectangle r, StringFormat sf)
		{
			for (int ox = -1; ox <= 1; ox++)
			{
				for (int oy = -1; oy <= 1; oy++)
				{
					DrawString(g, t, f, Brushes.White, r, sf, ox, oy);
				}
			}

			g.DrawString(t, f, b, r, sf);
		}

		public static void DrawString(Graphics g, String t, Font f, Brush b, Rectangle r, StringFormat sf)
		{
			DrawString(g, t, f, b, r, sf, 0, 0);
		}

		public static void DrawString(Graphics g, String t, Font f, Brush b, Rectangle r, StringFormat sf, int ox, int oy)
		{
			Rectangle rt = r;
			rt.Offset(ox, oy);
			g.DrawString(t, f, b, rt, sf);
		}

		public static void FillRectangle(Graphics g, Brush b, Rectangle r)
		{
			try
			{
				g.FillRectangle(b, r);
			}
			catch
			{

			}
		}

		public static void DrawRectangle(Graphics g, Pen p, Rectangle r)
		{
			try
			{
				g.DrawRectangle(p, r);
			}
			catch
			{

			}
		}

		public static void DrawLine(Graphics g, Pen p, Point from, Point to)
		{
			try
			{
				g.DrawLine(p, from, to);
			}
			catch
			{

			}
		}
	}
}

#pragma warning restore CA1416 // Windows only
